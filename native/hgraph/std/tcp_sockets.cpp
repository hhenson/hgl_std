#include "std/tcp_sockets.hpp"

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <condition_variable>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <exception>
#include <iterator>
#include <list>
#include <map>
#include <mutex>
#include <set>
#include <stdexcept>
#include <system_error>
#include <thread>
#include <utility>

#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#ifdef __APPLE__
#include <sys/event.h>
#endif
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/uio.h>
#include <unistd.h>

namespace hgl_std {
// Named, because socket.cpp includes this file: a class of an unnamed namespace in a
// member of TcpSockets::Run would then be warned of (-Wsubobject-linkage).
namespace tcp_detail {

using Clock = std::chrono::steady_clock;
using Time = Clock::time_point;

// A write to a broken connection gives an error and raises no SIGPIPE. macOS has no such
// flag: there it is an option of the socket (`set_up`).
#ifdef MSG_NOSIGNAL
constexpr int no_signal = MSG_NOSIGNAL;
#else
constexpr int no_signal = 0;
#endif

// An open descriptor, closed with its object.
class Descriptor {
public:
    Descriptor() = default;
    explicit Descriptor(int descriptor) : descriptor_(descriptor) {}
    Descriptor(Descriptor&& other) noexcept
        : descriptor_(std::exchange(other.descriptor_, -1)) {}
    Descriptor& operator=(Descriptor&& other) noexcept {
        std::swap(descriptor_, other.descriptor_);
        return *this;
    }
    ~Descriptor() {
        if (descriptor_ >= 0) ::close(descriptor_);
    }

    explicit operator bool() const { return descriptor_ >= 0; }
    int get() const { return descriptor_; }

private:
    int descriptor_ = -1;
};

// Closed in a program this one starts, and never waited in.
void set_flags(int descriptor) {
    ::fcntl(descriptor, F_SETFD, FD_CLOEXEC);
    ::fcntl(descriptor, F_SETFL, ::fcntl(descriptor, F_GETFL) | O_NONBLOCK);
}

std::string text_of(int error) { return std::generic_category().message(error); }

bool would_wait(int error) { return error == EAGAIN || error == EWOULDBLOCK; }

std::string text_of(const TcpAddress& address) {
    return address.host + " port " + std::to_string(address.port);
}

// ---- Addresses ----

struct Address {
    sockaddr_storage address{};
    socklen_t length = 0;
    int family = 0;

    sockaddr* get() { return reinterpret_cast<sockaddr*>(&address); }
    const sockaddr* get() const { return reinterpret_cast<const sockaddr*>(&address); }
};

// As numbers. The port is -1 where the system does not say.
TcpAddress numbers_of(const Address& address) {
    char host[NI_MAXHOST];
    char port[NI_MAXSERV];
    if (::getnameinfo(address.get(), address.length, host, sizeof host, port, sizeof port,
                      NI_NUMERICHOST | NI_NUMERICSERV) != 0) {
        return {"an address", -1};
    }
    return {host, std::strtol(port, nullptr, 10)};
}

// The address that `host` writes as numbers. It asks no other host, so it does not wait.
std::optional<Address> address_of(const std::string& host, std::int64_t port) {
    addrinfo hints{};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_flags = AI_NUMERICHOST | AI_NUMERICSERV;
    addrinfo* first = nullptr;
    if (::getaddrinfo(host.c_str(), std::to_string(port).c_str(), &hints, &first) != 0) {
        return std::nullopt;
    }
    std::optional<Address> found;
    if (first != nullptr && first->ai_addrlen <= sizeof(sockaddr_storage)) {
        found.emplace();
        std::memcpy(&found->address, first->ai_addr, first->ai_addrlen);
        found->length = static_cast<socklen_t>(first->ai_addrlen);
        found->family = first->ai_family;
    }
    if (first != nullptr) ::freeaddrinfo(first);
    return found;
}

// Each once: a search may give one twice, which could not be listened at twice.
std::vector<Address> addresses_of(const TcpFound& found, std::int64_t port) {
    std::vector<Address> addresses;
    for (const auto& host : found.addresses) {
        const auto address = address_of(host, port);
        if (!address) continue;
        const bool there = std::any_of(addresses.begin(), addresses.end(), [&](const Address& each) {
            return each.length == address->length &&
                   std::memcmp(&each.address, &address->address, each.length) == 0;
        });
        if (!there) addresses.push_back(*address);
    }
    return addresses;
}

TcpFound system_search(const std::string& host) {
    addrinfo hints{};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    addrinfo* first = nullptr;
    const int code = ::getaddrinfo(host.c_str(), nullptr, &hints, &first);
    TcpFound found;
    if (code != 0) found.error = code == EAI_SYSTEM ? text_of(errno) : ::gai_strerror(code);
    for (const addrinfo* next = first; next != nullptr; next = next->ai_next) {
        if (next->ai_addrlen > sizeof(sockaddr_storage)) continue;
        Address address;
        std::memcpy(&address.address, next->ai_addr, next->ai_addrlen);
        address.length = static_cast<socklen_t>(next->ai_addrlen);
        found.addresses.push_back(numbers_of(address).host);
    }
    if (first != nullptr) ::freeaddrinfo(first);
    return found;
}

// The searches for the addresses of names. One that runs can be neither cancelled nor given
// a time, so each runs on a thread that nothing waits for, and that holds this and nothing
// of the socket. One that waits for a thread can be taken back, and a stop takes all of them
// back. A thread ends when there is no search left. All starts share them, so that no more
// than `most` run at a time.
class Searches : public std::enable_shared_from_this<Searches> {
public:
    using Told = std::function<void(TcpFound&&)>;

    Searches(std::function<TcpFound(const std::string&)> search, std::size_t most)
        : search_(search ? std::move(search) : system_search), most_(most) {}

    // A start may add searches until its stop, which comes from another thread than they do.
    void open() {
        const std::lock_guard lock(mutex_);
        open_ = true;
    }
    void close() {
        const std::lock_guard lock(mutex_);
        open_ = false;
        wanted_.clear();
    }

    // Its number, for `cancel`.
    std::uint64_t add(std::string host, Told told) {
        std::uint64_t number = 0;
        {
            const std::lock_guard lock(mutex_);
            number = ++last_;
            if (!open_) return number;
            wanted_.emplace(number, Wanted{std::move(host), std::move(told)});
            if (running_ >= most_) return number;
            ++running_;
        }
        try {
            std::thread([self = shared_from_this()] { self->run(); }).detach();
        } catch (const std::system_error& error) {
            // The threads there are take it, or it has failed.
            std::map<std::uint64_t, Wanted> left;
            {
                const std::lock_guard lock(mutex_);
                if (--running_ == 0) left.swap(wanted_);
            }
            for (auto& [each, wanted] : left) wanted.told({{}, error.what()});
        }
        return number;
    }

    // It is not begun any more. One that runs already goes on, and is told of.
    void cancel(std::uint64_t number) {
        const std::lock_guard lock(mutex_);
        wanted_.erase(number);
    }

private:
    struct Wanted {
        std::string host;
        Told told;
    };

    void run() {
        for (;;) {
            Wanted next;
            {
                const std::lock_guard lock(mutex_);
                if (wanted_.empty()) {
                    --running_;
                    return;
                }
                next = std::move(wanted_.begin()->second);
                wanted_.erase(wanted_.begin());
            }
            TcpFound found;
            try {
                found = search_(next.host);
            } catch (const std::exception& error) {
                found = {{}, error.what()};
            }
            if (found.addresses.empty() && found.error.empty()) {
                found.error = "the host has no address";
            }
            next.told(std::move(found));
        }
    }

    const std::function<TcpFound(const std::string&)> search_;
    const std::size_t most_;
    std::mutex mutex_;
    std::map<std::uint64_t, Wanted> wanted_;  // the oldest first
    std::uint64_t last_ = 0;
    std::size_t running_ = 0;
    bool open_ = false;
};

// ---- Sockets ----

// The system asks, and the other side's system answers. It counts in whole seconds, and
// Linux takes no more than 32,767 of them (STDSOCKET-16).
void set_keep_alive(int socket, std::chrono::microseconds every, int tries) {
    const int seconds = static_cast<int>(std::clamp<std::int64_t>(
        std::chrono::ceil<std::chrono::seconds>(every).count(), 1, 32'767));
    const int on = 1;
#ifdef TCP_KEEPIDLE
    constexpr int first = TCP_KEEPIDLE;
#else
    constexpr int first = TCP_KEEPALIVE;  // the name on macOS
#endif
    ::setsockopt(socket, IPPROTO_TCP, first, &seconds, sizeof seconds);
    ::setsockopt(socket, IPPROTO_TCP, TCP_KEEPINTVL, &seconds, sizeof seconds);
    ::setsockopt(socket, IPPROTO_TCP, TCP_KEEPCNT, &tries, sizeof tries);
    ::setsockopt(socket, SOL_SOCKET, SO_KEEPALIVE, &on, sizeof on);
}

int socket_error(int socket) {
    int error = 0;
    socklen_t length = sizeof error;
    return ::getsockopt(socket, SOL_SOCKET, SO_ERROR, &error, &length) == 0 ? error : errno;
}

// Whether the answer to a connection that was asked for is there, without a wait.
bool answered(int socket) {
    pollfd looked{socket, POLLOUT, 0};
    int count = 0;
    do {
        count = ::poll(&looked, 1, 0);
    } while (count < 0 && errno == EINTR);
    return count > 0;
}

// Where nothing listens on a local port, the system may choose that same port for this
// side, and TCP then connects the socket to itself.
bool to_itself(int socket) {
    Address here;
    Address there;
    here.length = sizeof here.address;
    there.length = sizeof there.address;
    return ::getsockname(socket, here.get(), &here.length) == 0 &&
           ::getpeername(socket, there.get(), &there.length) == 0 && here.length == there.length &&
           std::memcmp(&here.address, &there.address, here.length) == 0;
}

// Has the other side see a broken connection, and no end, once this is closed.
void break_when_closed(int socket) {
    const linger none{1, 0};
    ::setsockopt(socket, SOL_SOCKET, SO_LINGER, &none, sizeof none);
}

class PlainBuffer final : public TcpBuffer {
public:
    explicit PlainBuffer(std::size_t size) : size_(size), data_(new char[size]) {}
    char* data() override { return data_.get(); }
    std::size_t capacity() const override { return size_; }

private:
    std::size_t size_;
    std::unique_ptr<char[]> data_;
};

// How the socket hears that a connection breaks of which it asks nothing else, as while the
// stream is paused.
#ifdef __APPLE__
// `poll` does not tell of it while bytes are unread. A queue of the kernel does: its
// descriptor is readable while there is something to take. Each connection is watched from
// when it is up until it is closed, which takes it out of the queue.
class Breaks {
public:
    static constexpr bool told_by_poll = false;

    explicit Breaks(const TcpSocketsOptions& options)
        : queue_(::kqueue()), low_water_(options.break_low_water), events_(options.break_events) {
        if (!queue_) throw std::system_error(errno, std::generic_category(), "std.socket: no queue");
        ::fcntl(queue_.get(), F_SETFD, FD_CLOEXEC);
    }

    int descriptor() const { return queue_.get(); }

    // The filter tells of the break, and of room to write, which nobody asks for here: the
    // mark, which no buffer reaches, has it do so only when all that was written has gone.
    // It says nothing of the other side's end. What is given is why it cannot be watched, or
    // zero.
    int watch(int socket, std::int64_t stream) {
        struct kevent wanted;
        EV_SET(&wanted, socket, EVFILT_WRITE, EV_ADD | EV_CLEAR, NOTE_LOWAT, low_water_,
               reinterpret_cast<void*>(static_cast<std::intptr_t>(stream)));
        while (::kevent(queue_.get(), &wanted, 1, nullptr, 0, nullptr) < 0) {
            if (errno != EINTR) return errno;
        }
        return 0;
    }

    // `told(stream, error)` for each that broke. What does not fit now is there next time.
    // What is given is why the queue says nothing, or zero.
    template <typename Told>
    int take(Told&& told) {
        const timespec at_once{};
        const int count = ::kevent(queue_.get(), nullptr, 0, events_.data(),
                                   static_cast<int>(events_.size()), &at_once);
        if (count < 0) return errno == EINTR ? 0 : errno;
        for (int at = 0; at < count; ++at) {
            const auto& event = events_[static_cast<std::size_t>(at)];
            // With no error it is this side that has ended.
            if ((event.flags & EV_EOF) == 0 || event.fflags == 0) continue;
            told(static_cast<std::int64_t>(reinterpret_cast<std::intptr_t>(event.udata)),
                 static_cast<int>(event.fflags));
        }
        return 0;
    }

private:
    Descriptor queue_;
    const std::intptr_t low_water_;
    std::vector<struct kevent> events_;  // kept only for its memory
};
#else
// `poll` tells of it unasked (`Stream::quiet`).
class Breaks {
public:
    static constexpr bool told_by_poll = true;

    explicit Breaks(const TcpSocketsOptions&) {}

    int descriptor() const { return -1; }  // `poll` passes over it
    int watch(int, std::int64_t) { return 0; }
    template <typename Told>
    int take(Told&&) {
        return 0;
    }
};
#endif

// ---- What other threads leave for the socket's ----

// What the program said in one cycle.
struct Cycle {
    Time at;
    TcpCommands said;
    // Of each `send`.
    struct Weighed {
        bool counted = false;   // in the gauge of its stream, which there was
        bool too_many = false;  // it finds too much there (STDSOCKET-5)
    };
    std::vector<Weighed> weighed;
};

// A token was let go: that of a piece of `bytes`, or that of a `true`.
struct LetGo {
    std::int64_t stream = 0;
    std::size_t bytes = 0;  // zero: a `true`
};

struct Answer {
    std::int64_t number = 0;  // a stream's, or a listener's below zero
    TcpFound found;
};

// A cycle may send several shared values larger than max_unsent (STDSOCKET-5).
using Unsent = __uint128_t;

std::string byte_count(Unsent bytes) {
    std::string digits;
    do {
        digits.push_back(static_cast<char>('0' + bytes % 10));
        bytes /= 10;
    } while (bytes);
    std::reverse(digits.begin(), digits.end());
    return digits;
}

// Per-stream summary of commands received after `stop`, folded as they arrive.
struct AfterStop {
    std::optional<bool> receiving;
    bool used = false;
    std::optional<bool> paused;
    bool dropped = false;
};

class Mailbox;

void mark_token_claimed(const std::shared_ptr<void>& token, std::uint64_t id);

// Tracks paused streams and claimed pieces whose tokens may outlive a start (STDSOCKET-28).
class Claims {
public:
    void attach(const std::shared_ptr<Mailbox>& mailbox) {
        const std::lock_guard lock(mutex_);
        active_ = mailbox;
    }
    void detach(const Mailbox* mailbox) {
        const std::lock_guard lock(mutex_);
        if (const auto current = active_.lock(); current.get() == mailbox) active_.reset();
    }

    std::uint64_t claim(std::int64_t stream) {
        const std::lock_guard lock(mutex_);
        const auto id = ++next_id_;
        given_[stream].insert(id);
        return id;
    }

    void release(std::int64_t stream, std::uint64_t id, const Mailbox* origin);

    void note_commands(const TcpCommands& said) {
        const std::lock_guard lock(mutex_);
        for (const auto number : said.taken) {
            kept_.erase(number);
            given_.erase(number);
        }
        for (const auto number : said.pause) paused_.insert(number);
        for (const auto number : said.resume) {
            paused_.erase(number);
            kept_.erase(number);
            given_.erase(number);
        }
    }

    bool reserved(std::int64_t stream) {
        const std::lock_guard lock(mutex_);
        return kept_.contains(stream) || given_.contains(stream);
    }

    std::set<std::int64_t> all_reserved() {
        const std::lock_guard lock(mutex_);
        std::set<std::int64_t> all = kept_;
        for (const auto& [stream, ids] : given_) {
            if (!ids.empty()) all.insert(stream);
        }
        return all;
    }

    void forget(std::int64_t stream) {
        const std::lock_guard lock(mutex_);
        if (kept_.contains(stream) || given_.contains(stream)) return;
        paused_.erase(stream);
    }

private:
    std::mutex mutex_;
    std::uint64_t next_id_ = 0;
    std::weak_ptr<Mailbox> active_;
    std::set<std::int64_t> paused_;
    std::map<std::int64_t, std::set<std::uint64_t>> given_;
    std::set<std::int64_t> kept_;
};

// All that has come since the last look. It is taken as one, so whoever sees that a cycle
// has ended has all that the program said in it. One is of one start, and its tokens hold
// it: one that is let go later changes nothing of the next start.
class Mailbox {
public:
    struct Mail {
        bool stopping = false;
        bool room = false;
        std::int64_t forwarded = 0;
        std::int64_t last_piece = 0;
        std::optional<TcpNews> unclaimed;
        std::vector<Cycle> cycles;
        std::vector<LetGo> let_go;
        std::vector<std::int64_t> released_claims;
        std::vector<Answer> answers;
    };

    Mailbox(const TcpSocketsOptions& options, std::shared_ptr<Claims> claims)
        : max_unsent_(static_cast<std::size_t>(options.max_unsent)),
          high_(static_cast<std::size_t>(options.pressure_high_mark)),
          claims_(std::move(claims)) {
        int ends[2];
        if (::pipe(ends) != 0) {
            throw std::system_error(errno, std::generic_category(), "std.socket: no pipe");
        }
        read_ = Descriptor(ends[0]);
        write_ = Descriptor(ends[1]);
        set_flags(ends[0]);
        set_flags(ends[1]);
    }

    // Readable while there is mail.
    int descriptor() const { return read_.get(); }

    Mail take() {
        const std::lock_guard lock(mutex_);
        if (std::exchange(said_, false)) {
            char byte = 0;
            while (::read(read_.get(), &byte, 1) < 0 && errno == EINTR) {
            }
        }
        retract_cancelled();
        Mail taken = std::exchange(mail_, Mail{});
        mail_.stopping = taken.stopping;
        taken.room = !busy_;
        return taken;
    }

    // ---- From other threads ----

    void stop() {
        const std::lock_guard lock(mutex_);
        mail_.stopping = true;
        offered_.notify_one();
        say();
    }

    void send(TcpCommands&& commands, Time at) {
        Cycle cycle{at, std::move(commands), {}};
        const std::lock_guard lock(mutex_);
        claims_->note_commands(cycle.said);
        if (mail_.stopping) {
            keep_words(cycle.said);
            return;
        }
        // What waited when the cycle began, of each stream it sends on (STDSOCKET-5).
        std::map<std::int64_t, Unsent> waited;
        cycle.weighed.reserve(cycle.said.send.size());
        for (const auto& each : cycle.said.send) {
            const auto gauge = gauges_.find(each.stream);
            if (gauge == gauges_.end()) {
                cycle.weighed.push_back({});  // `Run::send` counts it
                continue;
            }
            const auto size = each.data.size;
            const auto before = waited.emplace(each.stream, gauge->second.unsent).first->second;
            cycle.weighed.push_back({true, size > 0 && before >= max_unsent_ && gauge->second.told});
            gauge->second.unsent += size;
        }
        mail_.cycles.push_back(std::move(cycle));
        say();
    }

    void let_go(LetGo what, std::uint64_t word) {
        const std::lock_guard lock(mutex_);
        if (word != 0) {
            const auto gauge = gauges_.find(what.stream);
            if (gauge != gauges_.end() && gauge->second.word == word) gauge->second.told = true;
        }
        if (mail_.stopping) return;
        mail_.let_go.push_back(what);
        say();
    }

    // A token from an earlier start was let go while this start is active.
    void released_claim(std::int64_t stream) {
        const std::lock_guard lock(mutex_);
        if (mail_.stopping) return;
        mail_.released_claims.push_back(stream);
        say();
    }

    void answer(Answer&& what) {
        const std::lock_guard lock(mutex_);
        if (mail_.stopping) return;
        mail_.answers.push_back(std::move(what));
        say();
    }

    // One handoff, including the call in progress. A connector waiting for
    // a cycle holds neither the mailbox lock nor the network thread.
    void forward(TcpSocketsOutput& output, const TcpSocketsOptions& options, auto note) {
        std::unique_lock lock(mutex_);
        for (;;) {
            offered_.wait(lock, [&] { return offer_ || mail_.stopping; });
            if (mail_.stopping) return;
            if (options.before_claim) {
                lock.unlock();
                options.before_claim();
                lock.lock();
                if (mail_.stopping) return;
                if (!offer_) continue;  // retracted while waiting
            }
            // A cycle may have arrived before or after the offer, while
            // the socket is still processing its previous turn.
            if (retract_cancelled()) {
                if (options.on_retraction) {
                    lock.unlock();
                    options.on_retraction();
                    lock.lock();
                }
                continue;
            }
            // Only a claimed item belongs in the next start's history.
            auto news = std::exchange(offer_, {});
            const auto number = news->stream;
            note(*news);
            if (news->piece && news->token) mark_token_claimed(news->token, claims_->claim(number));
            if (news->piece && news->piece->last && news->token) {
                mail_.last_piece = number;
                say();
            }
            lock.unlock();
            output.give(std::move(*news));
            news.reset();
            lock.lock();
            mail_.forwarded = number;
            busy_ = false;
            say();
        }
    }

    bool offer(TcpNews&& news) {
        const std::lock_guard lock(mutex_);
        if (mail_.stopping || busy_) return false;
        busy_ = true;
        offer_.emplace(std::move(news));
        offered_.notify_one();
        return true;
    }

    // A new high must precede any data the sender has yet to claim.
    std::optional<TcpNews> before_pressure() {
        const std::lock_guard lock(mutex_);
        if (!offer_ || !offer_->piece || !offer_->token) return {};
        busy_ = false;
        say();
        return std::exchange(offer_, {});
    }

    // What the next start has to know, once both threads have ended.
    std::map<std::int64_t, AfterStop> said_after_stop() {
        const std::lock_guard lock(mutex_);
        return std::exchange(after_stop_, {});
    }

    // ---- From the socket's thread ----

    bool stopping() {
        const std::lock_guard lock(mutex_);
        return mail_.stopping;
    }

    void open(std::int64_t stream) {
        const std::lock_guard lock(mutex_);
        gauges_.emplace(stream, Gauge{});
    }
    // Nothing sent on it counts from here on.
    void close(std::int64_t stream) {
        const std::lock_guard lock(mutex_);
        gauges_.erase(stream);
    }
    // Sent before the stream had a gauge: in the cycle that asked for its connection.
    void sent(std::int64_t stream, std::size_t bytes) {
        const std::lock_guard lock(mutex_);
        const auto gauge = gauges_.find(stream);
        if (gauge != gauges_.end()) gauge->second.unsent += bytes;
    }
    void written(std::int64_t stream, std::size_t bytes) {
        const std::lock_guard lock(mutex_);
        const auto gauge = gauges_.find(stream);
        if (gauge != gauges_.end()) gauge->second.unsent -= bytes;
    }
    // The newest word on the stream's pressure: the number of a `true`, or zero for a `false`.
    void word(std::int64_t stream, std::uint64_t word) {
        const std::lock_guard lock(mutex_);
        const auto gauge = gauges_.find(stream);
        if (gauge == gauges_.end()) return;
        gauge->second.word = word;
        gauge->second.told = false;
    }

private:
    // The program goes on between a stop and the next start. Fold only what says who takes
    // the bytes that wait into per-stream state, and drop sent payloads. Under `mutex_`.
    void keep_words(const TcpCommands& said) {
        const auto mark = [this](std::int64_t number, auto&& change) {
            auto& state = after_stop_[number];
            if (!state.dropped) change(state);
        };
        for (const auto number : said.receive) {
            mark(number, [](AfterStop& s) {
                s.receiving = true;
                s.used = true;
            });
        }
        for (const auto number : said.leave) {
            mark(number, [](AfterStop& s) { s.receiving = false; });
        }
        for (const auto number : said.pause) {
            mark(number, [](AfterStop& s) { s.paused = true; });
        }
        for (const auto number : said.resume) {
            mark(number, [](AfterStop& s) { s.paused = false; });
        }
        for (const auto& each : said.send) {
            mark(each.stream, [](AfterStop& s) { s.used = true; });
        }
        for (const auto number : said.finish) after_stop_[number].dropped = true;
        for (const auto number : said.close) after_stop_[number].dropped = true;
    }

    // Whichever thread wins the lock returns the offer with the cycles
    // that invalidate it. Their wakeup is already pending in the pipe.
    bool retract_cancelled() {
        if (!offer_ || (!mail_.stopping && !cancelled())) return false;
        mail_.unclaimed = std::exchange(offer_, {});
        busy_ = false;
        return true;
    }

    bool cancelled() const {
        for (const auto& cycle : mail_.cycles) {
            const auto& said = cycle.said;
            if (offer_->piece && offer_->token) {
                const auto includes = [&](const auto& numbers) {
                    return std::find(numbers.begin(), numbers.end(), offer_->stream) != numbers.end();
                };
                if (includes(said.pause) || includes(said.leave) ||
                    includes(said.close) || includes(said.finish)) return true;
                // A submitted write can raise pressure before press() runs.
                // Writes below the high mark leave unrelated data alone.
                for (const auto& send : said.send) {
                    if (!send.data.size) continue;
                    const auto it = gauges_.find(send.stream);
                    if (it != gauges_.end() && !it->second.word && it->second.unsent >= high_) return true;
                }
            }
            for (const auto& on : said.unlisten) {
                if ((offer_->accepted && offer_->accepted->on == on) || offer_->not_listening == on) return true;
            }
        }
        return false;
    }

    struct Gauge {
        Unsent unsent = 0;           // sent by the program, and not with the system yet
        std::uint64_t word = 0;
        bool told = false;        // `word` is a `true`, and a cycle that had it has ended
    };

    // Under `mutex_`.
    void say() {
        if (std::exchange(said_, true)) return;
        const char byte = 0;
        while (::write(write_.get(), &byte, 1) < 0 && errno == EINTR) {
        }
    }

    const std::size_t max_unsent_;
    const std::size_t high_;
    const std::shared_ptr<Claims> claims_;
    Descriptor read_;
    Descriptor write_;
    std::mutex mutex_;
    Mail mail_;
    std::condition_variable offered_;
    std::optional<TcpNews> offer_;
    bool busy_ = false;  // occupied until give returns
    bool said_ = false;  // there is a byte in the pipe
    std::map<std::int64_t, Gauge> gauges_;
    std::map<std::int64_t, AfterStop> after_stop_;
};

inline void Claims::release(std::int64_t stream, std::uint64_t id, const Mailbox* origin) {
    if (id == 0) return;
    std::shared_ptr<Mailbox> wake;
    {
        const std::lock_guard lock(mutex_);
        const auto at = given_.find(stream);
        if (at == given_.end() || at->second.erase(id) == 0) return;
        if (at->second.empty()) given_.erase(at);
        if (paused_.contains(stream)) {
            kept_.insert(stream);
        } else if (!kept_.contains(stream) && !given_.contains(stream)) {
            if (auto active = active_.lock(); active && active.get() != origin) {
                wake = std::move(active);
            }
        }
    }
    if (wake) wake->released_claim(stream);
}

// Goes with a piece, or with a `true` (its `word` is not zero).
class Token {
public:
    Token(std::shared_ptr<Mailbox> to, std::shared_ptr<Claims> claims, LetGo what, std::uint64_t word)
        : to_(std::move(to)), claims_(std::move(claims)), what_(what), word_(word) {}
    Token(const Token&) = delete;
    Token& operator=(const Token&) = delete;
    ~Token() {
        if (claims_) claims_->release(what_.stream, claim_id_.load(std::memory_order_acquire), to_.get());
        to_->let_go(what_, word_);
    }

    void claimed(std::uint64_t id) { claim_id_.store(id, std::memory_order_release); }

private:
    const std::shared_ptr<Mailbox> to_;
    const std::shared_ptr<Claims> claims_;
    const LetGo what_;
    const std::uint64_t word_;
    std::atomic<std::uint64_t> claim_id_{0};
};

inline void mark_token_claimed(const std::shared_ptr<void>& token, std::uint64_t id) {
    static_cast<Token*>(token.get())->claimed(id);
}

// ---- What is open ----

// One value to write, and how much of it is with the system.
struct Writing {
    TcpData data;
    TcpBlocks part{};
    std::size_t next = 0;  // first byte after this range
    std::size_t block = 0;
    std::size_t at = 0;

    void prepare(std::size_t limit) {
        if (block < part.blocks.size()) return;
        const auto end = next + std::min(limit, data.size - next);
        part = data.range(next, end);
        next = end;
        block = 0;
    }
};

struct Stream {
    enum class Phase {
        searching,   // for the addresses of its host
        connecting,
        up,
        failed,      // the connection is kept for the bytes that arrived before the failure
        released,    // there is no connection, or none any longer
    };

    std::int64_t number = 0;
    std::string place;
    Phase phase = Phase::searching;
    Descriptor socket;
    bool counted = false;  // against `max_connections`
    bool over = false;     // and told so

    // Before it is up.
    TcpAddress to;
    Time until;           // for all of it
    Time address_until;   // for the address that is asked
    std::uint64_t search = 0;  // its number, while `searching`
    std::vector<Address> addresses;
    std::size_t next = 0;  // the address to ask next
    std::string why;       // the last one did not answer

    // What comes.
    std::int64_t after_open = 0;  // last opening that must precede these bytes
    bool receiving = false;
    bool used = false;  // the program has received it, or has sent on it
    bool paused = false;
    std::deque<TcpBlock> held;  // read, and not given yet
    std::size_t held_bytes = 0;
    std::size_t queued = 0;     // `held_bytes`, and the piece whose token is out (STDSOCKET-2)
    std::optional<TcpNews> deferred;  // retracted data still counts against queued
    bool piece_out = false;     // the token of the last piece is out
    bool bytes_wait = false;    // in the system, while nothing here takes them
    bool read_over = false;     // the other side's end was read
    bool end_given = false;
    std::optional<TcpFailure> failure;  // to be given behind `held`
    std::size_t arrived = 0;    // before the failure, and with the system until there is room

    // What goes.
    std::deque<Writing> unsent;
    Unsent unsent_bytes = 0;
    bool blocked = false;    // the system took no more
    bool end_asked = false;  // the program has sent its end
    bool finishing = false;  // the program has no more to do with it
    bool shut = false;       // this side has ended
    // Until a high is offered, repeated crossings need only that high
    // and the final low. The list keeps the low stable across other streams.
    std::size_t pending_lows = 0;
    std::uint64_t pending_high = 0;
    std::list<TcpNews>::iterator pending_low;
    bool pressed = false;    // the last word on its pressure is `true`
    Time moved;              // when bytes last went, or began to wait
    Time try_at;             // to write, though the system has not said that it can
    bool noticed = false;    // the log says that nothing moves
    Time drain_until;

    // Where `poll` tells of a break (`Breaks`), it also tells that both sides have ended, and
    // would go on telling: it is not asked again until the stream reads. What breaks behind
    // that is found by the next read.
    bool quiet = false;
};

struct Listener {
    std::int64_t attempt = 0;
    std::int64_t number = 0;  // below zero
    TcpAddress on;
    std::uint64_t search = 0;  // its number, or zero for an address that is no name
    std::vector<Descriptor> sockets;
};

// A time that is not known to matter.
constexpr Time never = Time::max();

}  // namespace tcp_detail

using namespace tcp_detail;

// The sender records claims in told between startup and stop under the mailbox lock.
// The socket thread reads it before the first offer and after taking stop.
struct TcpSockets::Carried {
    // What the program has been told of a stream that is not over for it.
    struct Told {
        bool pressed = false;
        bool ended = false;   // the other side's end
        bool failed = false;
        bool closed = false;  // it was over, and only that was not told
        std::optional<TcpFailure> failure;  // known, and not told
    };

    explicit Carried(const TcpSocketsOptions& options)
        : claims(std::make_shared<Claims>()),
          searches(std::make_shared<Searches>(options.search, options.max_searches)) {}

    std::map<std::int64_t, Told> told;
    std::vector<std::pair<TcpAddress, std::int64_t>> listening;
    // A connection that was asked for, and whose opening was not told (STDSOCKET-7).
    struct Asked {
        std::int64_t number = 0;  // zero: it has none yet
        TcpConnect connect;
        std::optional<TcpFailure> failure;  // why there is none, where that was known
    };
    std::vector<Asked> asked;
    // Bytes (or an observed end) that were read and not given. They come before the failure (STDSOCKET-9/12).
    struct Left {
        std::deque<TcpBlock> held;
        bool receiving = false;
        bool used = false;
        bool paused = false;
        bool read_over = false;
    };
    std::map<std::int64_t, Left> left;
    const std::shared_ptr<Claims> claims;
    const std::shared_ptr<Searches> searches;

    // A cycle that no start has done. Of the streams in `left`, what it says of who takes them.
    void heed(const TcpCommands& said) {
        const auto each_of = [this](const std::vector<std::int64_t>& numbers, auto&& change) {
            for (const auto number : numbers) {
                if (const auto at = left.find(number); at != left.end()) change(at->second);
            }
        };
        each_of(said.receive, [](Left& each) { each.receiving = each.used = true; });
        each_of(said.leave, [](Left& each) { each.receiving = false; });
        each_of(said.pause, [](Left& each) { each.paused = true; });
        each_of(said.resume, [](Left& each) { each.paused = false; });
        for (const auto& each : said.send) {
            if (const auto at = left.find(each.stream); at != left.end()) at->second.used = true;
        }
        for (const auto number : said.finish) left.erase(number);
        for (const auto number : said.close) left.erase(number);
    }

    void heed(const std::map<std::int64_t, AfterStop>& words) {
        for (const auto& [number, change] : words) {
            const auto at = left.find(number);
            if (at == left.end()) continue;
            if (change.dropped) {
                left.erase(at);
                continue;
            }
            if (change.receiving) at->second.receiving = *change.receiving;
            if (change.used) at->second.used = true;
            if (change.paused) at->second.paused = *change.paused;
        }
    }
};

class TcpSockets::Run {
public:
    Run(const TcpSocketsOptions& options, TcpSocketsOutput& output, Carried& carried)
        : options_(options),
          output_(output),
          carried_(carried),
          mailbox_(std::make_shared<Mailbox>(options, carried.claims)),
          breaks_(options),
          dropped_(options.plain_buffer) {
        carried_.claims->attach(mailbox_);
    }

    // The thread may call `TcpSockets::send`, which reads `run_`. So `run_` is written before
    // `begin`, and changed only after `end`.
    void begin() {
        carried_.searches->open();
        try {
            if (output_.may_wait()) {
                sender_ = std::thread([this] {
                    mailbox_->forward(output_, options_, [this](const TcpNews& item) { note(item); });
                });
            }
            thread_ = std::thread([this] { run(); });
        } catch (...) {
            end();
            throw;
        }
    }
    // Neither thread can call send after this returns.
    void end() {
        stop();
        if (thread_.joinable()) thread_.join();
        if (sender_.joinable()) sender_.join();
        carried_.claims->detach(mailbox_.get());
    }

    // Between `end` and the next start: what the program said and did since the stop.
    void hand_over() { carried_.heed(mailbox_->said_after_stop()); }

    void send(TcpCommands&& commands) { mailbox_->send(std::move(commands), current_time()); }
    void stop() {
        mailbox_->stop();
        carried_.searches->close();
    }

private:
    Time current_time() const { return options_.manual_time ? options_.manual_time() : Clock::now(); }

    // ---- The socket's thread ----

    void run() {
        for (bool first = true;; first = false) {
            Mailbox::Mail mail = mailbox_->take();
            if (mail.stopping) {
                if (mail.unclaimed) news_.push_front(std::move(*mail.unclaimed));
                leave_the_rest(std::move(mail.cycles));
                return;
            }
            // Not before: a start that is stopped at once leaves it to the next one.
            if (first) tell_of_the_start_before();
            if (mail.unclaimed) {
                if (mail.unclaimed->piece) {
                    defer(std::move(*mail.unclaimed));
                } else {
                    news_.push_front(std::move(*mail.unclaimed));
                    if (const auto& on = news_.front().not_listening) {
                        failed_listeners_.emplace(*on, news_.begin());
                    }
                }
            }
            if (mail.last_piece) {
                if (auto* stream = find(mail.last_piece)) mark_end(*stream);
            }
            for (const auto& each : mail.let_go) let_go(each);
            for (const auto number : mail.released_claims) {
                if (const auto found = streams_.find(number); found != streams_.end()) {
                    count_no_more(found->second);
                }
            }
            for (auto& each : mail.cycles) do_cycle(std::move(each));
            for (auto& each : mail.answers) answer(std::move(each));
            work(mail.room);
            if (mail.room) give_what_fits();
            if (mail.forwarded) place(TcpPlace::forwarded, mail.forwarded);
            // What the output has said meanwhile is read before the network is waited for.
            wait();
        }
    }

    // The next start tells what the program has not been told, and nothing stays open until
    // then (STDSOCKET-11). `unseen`: cycles that came with the stop, of which nothing was done.
    void leave_the_rest(std::vector<Cycle> unseen) {
        std::set<std::int64_t> more;  // more than its end was not told
        std::set<std::int64_t> unclaimed_ends;  // unclaimed bare `last: true` pieces in `news_`
        std::map<std::int64_t, std::size_t> asked;  // where in `carried_.asked` a stream is
        for (auto& news : news_) {
            if (news.opened) {
                asked.emplace(news.stream, carried_.asked.size());
                carried_.asked.push_back({news.stream, std::move(*news.opened), {}});
            } else if (const auto at = asked.find(news.stream); at != asked.end() && news.failure) {
                carried_.asked[at->second].failure = std::move(news.failure);
                continue;
            }
            if (const auto told = carried_.told.find(news.stream); told != carried_.told.end() && news.failure) {
                told->second.failure = news.failure;
            }
            if (news.not_listening) carried_.listening.emplace_back(*news.not_listening, *news.attempt);
            if (news.piece || news.failure) more.insert(news.stream);
            if (news.piece && news.token) {  // not given: its bytes go back
                defer(std::move(news));
                continue;
            }
            if (news.piece && news.piece->last) unclaimed_ends.insert(news.stream);
            const auto told = carried_.told.find(news.stream);
            if (told != carried_.told.end() && news.over && more.count(news.stream) == 0) {
                told->second.closed = true;
            }
        }
        // What is still with the system is lost with the connection.
        for (auto& [number, stream] : streams_) {
            const auto told = carried_.told.find(number);
            const bool known = told != carried_.told.end() || asked.contains(number);
            if (stream.over || stream.finishing || nobody_receives(stream) || !known) continue;
            const bool already_ended = told != carried_.told.end() && told->second.ended;
            bool read_over =
                ((stream.read_over && !stream.end_given) || unclaimed_ends.contains(number)) && !already_ended;
            if (stream.deferred) {
                if (stream.deferred->piece->last && !already_ended) read_over = true;
                auto& blocks = stream.deferred->piece->blocks;
                stream.held.insert(stream.held.begin(), std::make_move_iterator(blocks.begin()),
                                   std::make_move_iterator(blocks.end()));
            }
            if (stream.held.empty() && !read_over) continue;
            carried_.left[number] = {std::move(stream.held), stream.receiving, stream.used, stream.paused, read_over};
        }
        // An unclaimed bare end may outlive its stream in `streams_` (already `over` or erased).
        for (const auto number : unclaimed_ends) {
            const auto told = carried_.told.find(number);
            const bool known = told != carried_.told.end() || asked.contains(number);
            const bool already_ended = told != carried_.told.end() && told->second.ended;
            if (!known || already_ended || carried_.left.contains(number)) continue;
            if (const auto it = streams_.find(number); it != streams_.end()) {
                if (it->second.finishing || nobody_receives(it->second)) continue;
                carried_.left[number] = {{}, it->second.receiving, it->second.used, it->second.paused, true};
            } else {
                carried_.left[number] = {{}, true, true, false, true};
            }
        }
        for (const auto& [number, listener] : listeners_)
            carried_.listening.emplace_back(listener.on, listener.attempt);
        for (auto& cycle : unseen) {
            carried_.heed(cycle.said);
            auto& listening = carried_.listening;
            for (auto& each : cycle.said.connect) carried_.asked.push_back({0, std::move(each), {}});
            for (const auto& on : cycle.said.listen) {
                const bool there = std::any_of(listening.begin(), listening.end(),
                                               [&](const auto& each) { return each.first == on; });
                if (!there) listening.emplace_back(on, cycle.said.attempt);
            }
            for (const auto& on : cycle.said.unlisten) {
                std::erase_if(listening, [&](const auto& each) { return each.first == on; });
            }
        }
        unseen.clear();
        news_.clear();
        listeners_.clear();
        for (auto& [number, stream] : streams_) {
            // One that waited behind bytes, or behind a token, is no news yet.
            if (stream.failure && !stream.over) {
                if (const auto told = carried_.told.find(number); told != carried_.told.end()) {
                    told->second.failure = stream.failure;
                } else if (const auto at = asked.find(number); at != asked.end()) {
                    carried_.asked[at->second].failure = stream.failure;
                }
            }
            release(stream, stream.failure.has_value());
        }
        streams_.clear();
        spare_ = {};
        // What was sent since the last look goes too, with no lock held: a token may keep the
        // mailbox for long.
        mailbox_->take();
    }

    void place(TcpPlace::Kind kind, std::int64_t number = 0) const {
        if (options_.on_place) options_.on_place({kind, number});
    }

    // After the other side's end it is a failure to write (STDSOCKET-12).
    void tell_of_the_start_before() {
        const std::string why = "the socket was started again";
        // Each opening goes before every failure, as in the cycle that asked (STDSOCKET-29).
        auto asked = std::exchange(carried_.asked, {});
        for (auto& each : asked) {
            if (each.number == 0) {
                // No connection was tried, so none broke.
                each.number = next_number();
                each.failure = not_connected(text_of(each.connect.to), refusal_of(each.connect.to).value_or(why));
            }
            TcpNews news = news_of(each.number);
            news.opened = std::move(each.connect);
            news.pressure = false;
            news_.push_back(std::move(news));
        }
        auto left = std::exchange(carried_.left, {});
        for (const auto number : carried_.claims->all_reserved()) {
            if (!left.contains(number)) keep_the_place(number);
        }
        for (const auto& [number, told] : carried_.told) {
            TcpNews news = news_of(number);
            if (!told.failed && !told.closed) {
                if (const auto at = left.find(number); at != left.end()) {
                    const bool ended = told.ended || at->second.read_over;
                    auto failure = told.failure.value_or(
                        TcpFailure{ended ? "std.socket.write" : "std.socket.read", why});
                    go_on(number, std::move(at->second), std::move(failure), told.pressed, told.ended, 0);
                    continue;
                }
                auto failure = told.failure.value_or(
                    TcpFailure{told.ended ? "std.socket.write" : "std.socket.read", why});
                news.failure = std::move(failure);
                news.pressure = false;
                news_.push_back(std::move(news));
            } else if (told.pressed) {
                news.pressure = false;
                news_.push_back(std::move(news));
            }
            news_of_the_end(number);
            carried_.claims->forget(number);
        }
        for (auto& each : asked) {
            if (const auto at = left.find(each.number); at != left.end()) {
                const bool ended = at->second.read_over;
                auto failure = each.failure.value_or(
                    TcpFailure{ended ? "std.socket.write" : "std.socket.read", why});
                go_on(each.number, std::move(at->second), std::move(failure), false, false, each.number);
                continue;
            }
            TcpNews news = news_of(each.number);
            news.failure = each.failure.value_or(TcpFailure{"std.socket.read", why});
            news_.push_back(std::move(news));
            news_of_the_end(each.number);
        }
        for (auto& [on, attempt] : std::exchange(carried_.listening, {})) not_listening(on, attempt, why);
    }

    // A stream that failed, and whose bytes or observed end wait: `deliver` gives them, the
    // failure and the end.
    void go_on(std::int64_t number, Carried::Left&& left, TcpFailure&& failure, bool pressed, bool end_given,
               std::int64_t after_open) {
        Stream& stream = streams_[number];
        stream.number = number;
        stream.after_open = after_open;
        stream.phase = Stream::Phase::released;
        stream.receiving = left.receiving;
        stream.used = left.used;
        stream.paused = left.paused;
        stream.read_over = left.read_over;
        stream.end_given = end_given;
        stream.held = std::move(left.held);
        for (const auto& block : stream.held) stream.held_bytes += block.size;
        stream.queued = stream.held_bytes;
        stream.failure = std::move(failure);
        stream.pressed = pressed;
        count(stream);
    }

    // One that is over here, and not yet for the program (STDSOCKET-28).
    void keep_the_place(std::int64_t number) {
        Stream& stream = streams_[number];
        stream.number = number;
        stream.phase = Stream::Phase::released;
        stream.over = true;
        count(stream);
        count_no_more(stream);  // it may be taken already
    }

    // ---- News ----

    static TcpNews news_of(std::int64_t number) {
        TcpNews news;
        news.stream = number;
        return news;
    }

    void news_of_the_end(std::int64_t number) {
        TcpNews news = news_of(number);
        news.over = true;
        news_.push_back(std::move(news));
    }

    std::int64_t next_number() const {
        if (options_.next_number) return options_.next_number();
        // TcpStream equality uses only the number, even across bindings (STDSOCKET-17).
        static std::atomic<std::int64_t> next{1};
        return next.fetch_add(1, std::memory_order_relaxed);
    }

    void not_listening(const TcpAddress& on, std::int64_t attempt, const std::string& why) {
        // Unlisten removes the pending failure before an address can be retried.
        if (failed_listeners_.contains(on)) return;
        const auto number = next_number();
        TcpNews news = news_of(number);
        news.attempt = attempt;
        news.not_listening = on;
        news.failure = TcpFailure{"std.socket.listen", "cannot listen at " + text_of(on) + ": " + why};
        news_.push_back(std::move(news));
        failed_listeners_.emplace(on, std::prev(news_.end()));
        news_of_the_end(number);
    }

    void give_what_fits() {
        while (!news_.empty()) {
            auto& next = news_.front();
            if (sender_.joinable()) data_turn_ = !next.piece || !next.token;
            if (next.opened || next.accepted) {
                last_open_ = next.stream;
            } else if (next.pressure) {
                if (auto* stream = find(next.stream)) {
                    if (*next.pressure) stream->pending_high = 0;
                    else --stream->pending_lows;
                }
            }
            if (next.over) incoming_.erase(next.stream);
            if (next.not_listening) {
                failed_listeners_.erase(*next.not_listening);
            }
            if (sender_.joinable()) {
                if (!mailbox_->offer(std::move(next))) return;
                news_.pop_front();
                return;
            }
            if (mailbox_->stopping()) return;
            note(next);
            if (next.piece && next.token) mark_token_claimed(next.token, carried_.claims->claim(next.stream));
            output_.give(std::move(next));
            news_.pop_front();
        }
    }

    // What the next start has to know of it.
    void note(const TcpNews& news) {
        if (news.over) {
            carried_.told.erase(news.stream);
            return;
        }
        auto& told = carried_.told[news.stream];
        if (news.pressure) told.pressed = *news.pressure;
        if (news.piece && news.piece->last) told.ended = true;
        if (news.failure) told.failed = true;
    }

    // ---- What was said ----

    Stream* find(std::int64_t number) {
        const auto found = streams_.find(number);
        return found == streams_.end() || found->second.over ? nullptr : &found->second;
    }

    void let_go(const LetGo& what) {
        if (what.bytes == 0) {
            --telling_;
            return;
        }
        const auto found = streams_.find(what.stream);
        if (found == streams_.end()) return;
        found->second.queued -= what.bytes;
        found->second.piece_out = false;
        count_no_more(found->second);
    }

    // By value: what a stream that is over does not take is let go before the next wait.
    void do_cycle(Cycle cycle) {
        TcpCommands& said = cycle.said;
        // First, so that a connection of this cycle finds their places (STDSOCKET-28). Also of
        // a stream that is over. A resume says the same of a piece that the service kept.
        for (const auto* numbers : {&said.taken, &said.resume}) {
            for (const auto number : *numbers) {
                if (const auto at = streams_.find(number); at != streams_.end()) count_no_more(at->second);
            }
        }
        for (const auto number : said.pause) {
            if (!streams_.contains(number)) carried_.claims->forget(number);
        }
        // The answers go before anything else of the cycle (STDSOCKET-29), and the first
        // connection is asked for once all of it is done.
        std::int64_t opened = 0;
        for (auto& each : said.connect) {
            Stream& stream = add(text_of(each.to));
            opened = stream.number;
            connect(stream, std::move(each), cycle.at);
        }
        for (const auto& on : said.listen) listen(on, said.attempt);
        if (!said.unlisten.empty()) cancel_accepts(said.unlisten);
        for (const auto& on : said.unlisten) {
            // An unoffered failure and its removal belong only to this
            // subscription. Do not retain them for a later listener.
            const auto failed = failed_listeners_.find(on);
            if (failed != failed_listeners_.end()) {
                news_.erase(failed->second, std::next(failed->second, 2));
                failed_listeners_.erase(failed);
            }
            const auto at = by_address_.find(on);
            if (at == by_address_.end()) continue;
            const auto listener = listeners_.find(at->second);
            carried_.searches->cancel(listener->second.search);
            listeners_.erase(listener);
            by_address_.erase(at);
        }
        const auto each_of = [this](const std::vector<std::int64_t>& numbers, auto&& change) {
            for (const auto number : numbers) {
                if (Stream* stream = find(number)) change(*stream);
            }
        };
        each_of(said.receive, [opened](Stream& stream) {
            if (!stream.receiving) stream.after_open = std::max(stream.after_open, opened);
            stream.receiving = stream.used = true;
            stream.bytes_wait = false;
        });
        each_of(said.leave, [](Stream& stream) { stream.receiving = false; });
        each_of(said.pause, [](Stream& stream) { stream.paused = true; });
        each_of(said.resume, [opened](Stream& stream) {
            if (stream.paused) stream.after_open = std::max(stream.after_open, opened);
            stream.paused = stream.bytes_wait = false;
        });
        for (std::size_t at = 0; at < said.send.size(); ++at) {
            if (Stream* stream = find(said.send[at].stream)) {
                send(*stream, std::move(said.send[at]), cycle.weighed[at]);
            }
        }
        each_of(said.finish, [this](Stream& stream) { finish(stream); });
        each_of(said.close, [this](Stream& stream) {
            release(stream, true);
            end(stream);
        });
    }

    void send(Stream& stream, TcpSend&& what, Cycle::Weighed weighed) {
        stream.used = true;
        if (stream.failure) return;
        const auto size = what.data.size;
        if (size > 0 && stream.end_asked) {
            fail(stream, {"std.socket.write", "bytes were sent to " + stream.place + " after the end"});
            return;
        }
        if (weighed.too_many) {
            fail(stream, {"std.socket.unsent_limit",
                          std::to_string(options_.max_unsent) + " bytes or more wait to be written to " +
                              stream.place});
            return;
        }
        if (size > 0) {
            if (stream.unsent.empty()) begin_to_wait(stream);
            stream.unsent.push_back({std::move(what.data)});
            stream.unsent_bytes += size;
            if (!weighed.counted) mailbox_->sent(stream.number, size);
        }
        if (what.last && !stream.end_asked) {
            stream.end_asked = true;
            if (stream.end_given) begin_to_wait(stream);
        }
    }

    // STDSOCKET-25: nobody receives it, and nobody sends on it any longer.
    void finish(Stream& stream) {
        if (stream.finishing) return;
        stream.finishing = true;
        // This side may have ended long ago. What comes is dropped from now on, and for as
        // long as after an end that is written now.
        stream.drain_until = current_time() + options_.drain_time;
        begin_to_wait(stream);
        drop_held(stream);
        // A failure that waited behind those bytes is given now, and ends it.
        if (stream.phase != Stream::Phase::up && stream.unsent.empty() && !stream.failure) {
            release(stream, true);
            end(stream);
        }
    }

    // Also those that a failure left with the system.
    void drop_held(Stream& stream) {
        stream.deferred.reset();
        stream.queued -= stream.held_bytes;
        stream.held.clear();
        stream.held_bytes = 0;
        if (stream.phase == Stream::Phase::failed) release(stream, true);
        count_no_more(stream);
    }

    void begin_to_wait(Stream& stream) {
        stream.moved = current_time();
        stream.noticed = false;
    }

    // ---- Connections that the program opens ----

    Stream& add(std::string place) {
        const std::int64_t number = next_number();
        Stream& stream = streams_[number];
        stream.number = stream.after_open = number;
        stream.place = std::move(place);
        mailbox_->open(number);
        return stream;
    }

    bool is_full() const { return counted_ >= options_.max_connections; }

    void count(Stream& stream) {
        stream.counted = true;
        ++counted_;
    }

    void connect(Stream& stream, TcpConnect&& asked, Time at) {
        stream.to = asked.to;
        TcpNews news = news_of(stream.number);
        news.opened = std::move(asked);
        news.pressure = false;
        news_.push_back(std::move(news));

        if (const auto why = refusal_of(stream.to)) return connect_failed(stream, *why);
        if (is_full()) {
            return connect_failed(stream, std::to_string(options_.max_connections) + " connections are open");
        }

        count(stream);
        // A time of years, so that the sum stays in the clock's range.
        const std::chrono::microseconds longest = std::chrono::hours(24 * 3'650);
        stream.until = at + std::min(options_.connect_timeout, longest);
        if (const auto address = address_of(stream.to.host, stream.to.port)) {
            stream.addresses.push_back(*address);
            stream.phase = Stream::Phase::connecting;
        } else {
            stream.search = search(stream.number, stream.to.host);
        }
    }

    // Why no connection to it is tried.
    std::optional<std::string> refusal_of(const TcpAddress& to) const {
        if (to.port < 1 || to.port > 65'535) return "a port is from 1 to 65535";
        if (!is_name(to.host)) return "no host has this name";
        if (options_.connect_timeout <= std::chrono::microseconds::zero()) return "connect_timeout is not above zero";
        if (!keep_alive_is_right()) return "keep_alive is not above zero";
        return std::nullopt;
    }

    // The system reads a name up to its first NUL, which would be another host's.
    static bool is_name(const std::string& host) {
        return !host.empty() && host.find('\0') == std::string::npos;
    }

    bool keep_alive_is_right() const {
        return !options_.keep_alive || *options_.keep_alive > std::chrono::microseconds::zero();
    }

    std::uint64_t search(std::int64_t number, const std::string& host) {
        return carried_.searches->add(host, [to = std::weak_ptr(mailbox_), number](TcpFound&& found) {
            if (const auto mailbox = to.lock()) mailbox->answer({number, std::move(found)});
        });
    }

    void answer(Answer&& what) {
        if (what.number < 0) {
            const auto listener = listeners_.find(what.number);
            if (listener == listeners_.end()) return;
            open(listener->second, what.found);
            return;
        }
        Stream* stream = find(what.number);
        if (stream == nullptr || stream->phase != Stream::Phase::searching) return;
        stream->addresses = addresses_of(what.found, stream->to.port);
        if (stream->addresses.empty()) return connect_failed(*stream, what.found.error);
        stream->phase = Stream::Phase::connecting;
    }

    void connect_failed(Stream& stream, const std::string& why) {
        fail(stream, not_connected(stream.place, why));
    }

    static TcpFailure not_connected(const std::string& place, const std::string& why) {
        return {"std.socket.connect", "cannot connect to " + place + ": " + why};
    }

    // Asks the next address, and those after it, until one is to be waited for. Each has an
    // equal share of the time that is left, so that those after one that never answers are
    // tried too (STDSOCKET-7).
    void ask_next(Stream& stream) {
        while (stream.next < stream.addresses.size()) {
            const Address& address = stream.addresses[stream.next];
            const auto now = current_time();
            if (now >= stream.until) {
                stream.why = numbers_of(address).host + " could not be asked in time";
                break;
            }
            const auto left = static_cast<std::int64_t>(stream.addresses.size() - stream.next);
            stream.address_until = now + (stream.until - now) / left;
            ++stream.next;
            if (options_.pending_socket) {
                stream.socket = Descriptor(options_.pending_socket());
                place(TcpPlace::asked, stream.number);
                return;
            }
            stream.socket = Descriptor(::socket(address.family, SOCK_STREAM, 0));
            if (!stream.socket) {
                stream.why = numbers_of(address).host + ": " + text_of(errno);
                continue;
            }
            set_up(stream.socket.get());
            const int error =
                ::connect(stream.socket.get(), address.get(), address.length) == 0 ? 0 : errno;
            if (error == EINPROGRESS || error == EINTR) {
                place(TcpPlace::asked, stream.number);
                return;
            }
            if (take_answer(stream, error)) return;
        }
        connect_failed(stream, stream.why);
    }

    // Whether the address that was asked has made the connection.
    bool take_answer(Stream& stream, int error) {
        if (error == 0 && !options_.pending_socket && to_itself(stream.socket.get())) error = ECONNREFUSED;
        // A refusal is ECONNREFUSED. These two are of a connection that was made and is broken
        // already, whose bytes may have arrived. The system tells the error once.
        const bool broken = error == ECONNRESET || error == EPIPE;
        if (error != 0 && !broken) {
            stream.why = numbers_of(stream.addresses[stream.next - 1]).host + ": " + text_of(error);
            stream.socket = Descriptor();
            return false;
        }
        stream.phase = Stream::Phase::up;
        begin_to_wait(stream);
        if (!broken) error = breaks_.watch(stream.socket.get(), stream.number);
        if (error != 0) lost(stream, error, false);
        return true;
    }

    void set_up(int socket) const {
        set_flags(socket);
        const int on = 1;
        ::setsockopt(socket, IPPROTO_TCP, TCP_NODELAY, &on, sizeof on);  // STDSOCKET-14
        if (options_.keep_alive) set_keep_alive(socket, *options_.keep_alive, options_.keep_alive_tries);
#ifdef SO_NOSIGPIPE
        ::setsockopt(socket, SOL_SOCKET, SO_NOSIGPIPE, &on, sizeof on);
#endif
    }

    // ---- Connections that come in ----

    void listen(const TcpAddress& on, std::int64_t attempt) {
        if (by_address_.contains(on)) return;
        if (on.port < 0 || on.port > 65'535) return not_listening(on, attempt, "a port is from 1 to 65535");
        if (!is_name(on.host)) return not_listening(on, attempt, "no host has this name");
        const auto number = --last_listener_;
        by_address_.emplace(on, number);
        Listener& listener = listeners_[number];
        listener.number = number;
        listener.attempt = attempt;
        listener.on = on;
        if (address_of(on.host, on.port)) {
            open(listener, {{on.host}, {}});
        } else {
            listener.search = search(listener.number, on.host);
        }
    }

    // At every address of its host. One that this system does not have is left out, while
    // there is another.
    void open(Listener& listener, const TcpFound& found) {
        std::string why = found.error;
        std::vector<std::int64_t> ports;
        for (const auto& address : addresses_of(found, listener.on.port)) {
            Descriptor socket(::socket(address.family, SOCK_STREAM, 0));
            int error = socket ? 0 : errno;
            if (socket) {
                set_flags(socket.get());
                const int on = 1;
                // A server that starts again finds connections of the one before, which are
                // no listener.
                ::setsockopt(socket.get(), SOL_SOCKET, SO_REUSEADDR, &on, sizeof on);
                // "::" is no address of IPv4, whose own listener may be beside it.
                if (address.family == AF_INET6) {
                    ::setsockopt(socket.get(), IPPROTO_IPV6, IPV6_V6ONLY, &on, sizeof on);
                }
                if (::bind(socket.get(), address.get(), address.length) != 0 ||
                    ::listen(socket.get(), options_.backlog) != 0) {
                    error = errno;
                }
            }
            if (error == 0) {
                Address here;
                here.length = sizeof here.address;
                if (::getsockname(socket.get(), here.get(), &here.length) == 0) {
                    ports.push_back(numbers_of(here).port);
                }
                listener.sockets.push_back(std::move(socket));
                continue;
            }
            why = numbers_of(address).host + ": " + text_of(error);
            if (error == EADDRNOTAVAIL || error == EAFNOSUPPORT) continue;
            listener.sockets.clear();
            ports.clear();
            break;
        }
        for (const auto port : ports) place(TcpPlace::listening, port);
        if (!listener.sockets.empty()) return;
        const TcpAddress on = listener.on;
        const auto attempt = listener.attempt;
        by_address_.erase(on);
        listeners_.erase(listener.number);
        not_listening(on, attempt, why);
    }

    // A later subscription at this address must not inherit peers
    // accepted for the previous one, even if they have already closed.
    void cancel_accepts(const std::vector<TcpAddress>& removed) {
        if (incoming_.empty()) return;
        const std::set<TcpAddress> cancelled(removed.begin(), removed.end());
        std::set<std::int64_t> retired;
        for (const auto& item : news_) {
            if (!item.accepted || !cancelled.contains(item.accepted->on)) continue;
            retired.insert(item.stream);
            incoming_.erase(item.stream);
            if (auto* stream = find(item.stream)) {
                release(*stream, true);
                end(*stream);
            }
        }
        if (!retired.empty()) {
            std::erase_if(news_, [&](const TcpNews& item) { return retired.contains(item.stream); });
        }
    }

    bool can_accept() const {
        return !is_full() && incoming_.size() < static_cast<std::size_t>(options_.max_connections);
    }

    void accept(const Listener& listener, int socket) {
        while (can_accept()) {
            Address from;
            from.length = sizeof from.address;
            Descriptor accepted(::accept(socket, from.get(), &from.length));
            if (!accepted) {
                if (errno == EINTR) continue;
                // The system has no room for another: it is asked again later.
                if (!would_wait(errno) && errno != ECONNABORTED) {
                    accept_at_ = current_time() + options_.accept_again;
                }
                return;
            }
            TcpAddress peer = numbers_of(from);
            Stream& stream = add(text_of(peer));
            incoming_.insert(stream.number);
            TcpNews news = news_of(stream.number);
            news.attempt = listener.attempt;
            news.accepted = TcpAccepted{std::move(peer), listener.on};
            news.pressure = false;
            news_.push_back(std::move(news));
            if (!keep_alive_is_right()) {
                connect_failed(stream, "keep_alive is not above zero");
                return;
            }
            count(stream);
            set_up(accepted.get());
            stream.socket = std::move(accepted);
            stream.phase = Stream::Phase::up;
            if (const int error = breaks_.watch(stream.socket.get(), stream.number); error != 0) {
                return lost(stream, error, false);
            }
        }
    }

    // ---- The end of a stream ----

    // Closes the connection. `broken`: the other side sees no end, as bytes may be lost.
    void release(Stream& stream, bool broken) {
        if (stream.phase == Stream::Phase::released) return;
        if (stream.phase == Stream::Phase::searching) carried_.searches->cancel(stream.search);
        if (stream.socket && broken) break_when_closed(stream.socket.get());
        stream.socket = Descriptor();
        stream.phase = Stream::Phase::released;
        stream.arrived = 0;
        count_no_more(stream);
        place(TcpPlace::released, stream.number);
    }

    // Once it is closed. One that failed counts for as long as bytes of it wait to be taken,
    // here or in a piece whose token is out: others that come in and break would else add to
    // them without a limit (STDSOCKET-28). So does one whose last piece is still out or kept
    // by the service behind a pause, until the token and any paused claim are resolved.
    void count_no_more(Stream& stream) {
        if (stream.phase != Stream::Phase::released || !stream.counted) return;
        if (stream.failure && !stream.over && stream.queued > 0) return;
        if (stream.piece_out) return;
        if (carried_.claims->reserved(stream.number)) return;
        stream.counted = false;
        --counted_;
    }

    // The stream is over, and its key goes behind its last event.
    void end(Stream& stream) {
        if (stream.over) return;
        if (std::exchange(stream.pressed, false)) {
            TcpNews news = news_of(stream.number);
            news.pressure = false;
            news_.push_back(std::move(news));
        }
        stream.over = true;
        stream.deferred.reset();
        stream.held.clear();
        stream.held_bytes = 0;
        count_no_more(stream);
        stream.unsent.clear();
        stream.unsent_bytes = {};
        mailbox_->close(stream.number);
        news_of_the_end(stream.number);
    }

    // Whether a failure waits for no reader of the bytes before it. One that has sent on the
    // stream, or has left it, may never receive it, and hears of the failure now
    // (STDSOCKET-11). For a stream that nothing has used yet they are kept: a program begins
    // to receive some cycles after a connection came in (STDSOCKET-19).
    static bool nobody_receives(const Stream& stream) { return stream.used && !stream.receiving; }

    // The bytes that have arrived come before the failure (STDSOCKET-12). As many are read now
    // as there is room for, and the connection is closed once all are (STDSOCKET-2). The
    // count is taken once: the other side may never cease to send.
    void fail(Stream& stream, TcpFailure&& what) {
        if (stream.over) return release(stream, true);
        if (stream.failure) return;
        if (stream.phase == Stream::Phase::up && !stream.read_over && !stream.finishing &&
            !nobody_receives(stream)) {
            int arrived = 0;
            if (::ioctl(stream.socket.get(), FIONREAD, &arrived) == 0 && arrived > 0) {
                stream.arrived = static_cast<std::size_t>(arrived);
                stream.phase = Stream::Phase::failed;
            }
        }
        stream.failure = std::move(what);
        stream.unsent.clear();
        stream.unsent_bytes = {};
        mailbox_->close(stream.number);
        take_arrived(stream);
    }

    void take_arrived(Stream& stream) {
        const auto most = static_cast<std::size_t>(options_.max_queued_bytes);
        while (stream.arrived > 0 && stream.queued < most) {
            const auto count = read_some(stream, std::min(stream.arrived, most - stream.queued));
            if (count < 0 && errno == EINTR) continue;
            // Some systems drop them when the other side breaks the connection meanwhile.
            stream.arrived = count > 0 ? stream.arrived - static_cast<std::size_t>(count) : 0;
        }
        if (stream.arrived == 0) release(stream, true);
    }

    // The connection is broken. After the other side's end it is a failure to write
    // (STDSOCKET-12).
    void lost(Stream& stream, int error, bool writing) {
        const bool write = writing || stream.read_over;
        fail(stream, {write ? "std.socket.write" : "std.socket.read",
                      (write ? "cannot write to " : "cannot read from ") + stream.place + ": " +
                          text_of(error)});
    }

    // ---- What comes ----

    // Whether the system is asked for bytes that the program will take.
    bool reads(const Stream& stream) const {
        return stream.phase == Stream::Phase::up && !stream.read_over && !stream.finishing &&
               stream.receiving && !stream.paused &&
               stream.queued < static_cast<std::size_t>(options_.max_queued_bytes);
    }

    // Whether an end or an error could come at once, with no bytes before it (STDSOCKET-22).
    bool looks(const Stream& stream) const {
        return stream.phase == Stream::Phase::up && !stream.read_over && !stream.finishing &&
               (stream.paused || !stream.receiving) && !stream.bytes_wait && stream.held.empty();
    }

    TcpBlock take_buffer() {
        if (spare_.buffer) return std::exchange(spare_, TcpBlock{});
        return {options_.buffer ? options_.buffer() : std::make_unique<PlainBuffer>(options_.plain_buffer), 0};
    }

    // One read of at most `most` bytes, behind those that are held. What `recv` gives.
    ssize_t read_some(Stream& stream, std::size_t most) {
        const auto size_of = [this](const TcpBlock& block) {
            return std::min(block.buffer->capacity(), options_.max_piece);
        };
        const bool more = stream.held.empty() || stream.held.back().size == size_of(stream.held.back());
        if (more) stream.held.push_back(take_buffer());
        TcpBlock& to = stream.held.back();
        const auto count = ::recv(stream.socket.get(), to.buffer->data() + to.size,
                                  std::min(most, size_of(to) - to.size), 0);
        if (count > 0) {
            place(TcpPlace::read, stream.number);
            to.size += static_cast<std::size_t>(count);
            stream.held_bytes += static_cast<std::size_t>(count);
            stream.queued += static_cast<std::size_t>(count);
        } else if (more) {
            const int error = errno;
            spare_ = std::move(stream.held.back());
            stream.held.pop_back();
            errno = error;
        }
        return count;
    }

    void read(Stream& stream) {
        // What broke meanwhile is asked for first: `recv` may tell of the end before it.
        if (std::exchange(stream.quiet, false)) {
            if (const int error = socket_error(stream.socket.get()); error != 0) {
                return lost(stream, error, false);
            }
        }
        std::size_t turn = 0;
        while (turn < options_.turn_bytes && reads(stream)) {
            const auto count = read_some(
                stream, std::min(options_.turn_bytes - turn,
                                 static_cast<std::size_t>(options_.max_queued_bytes) - stream.queued));
            if (count > 0) {
                turn += static_cast<std::size_t>(count);
            } else if (count == 0) {
                stream.read_over = true;
            } else if (would_wait(errno)) {
                return;
            } else if (errno != EINTR) {
                lost(stream, errno, false);
            }
        }
    }

    // Bytes stay in the system, so that TCP slows the other side.
    void look(Stream& stream) {
        char byte = 0;
        const auto count = ::recv(stream.socket.get(), &byte, 1, MSG_PEEK);
        if (count > 0) {
            stream.bytes_wait = true;
            place(TcpPlace::kept, stream.number);
        } else if (count == 0) {
            stream.read_over = true;
        } else if (!would_wait(errno) && errno != EINTR) {
            lost(stream, errno, false);
        }
    }

    // Nobody receives it any longer. What comes is dropped, or the system would break the
    // connection when it is closed, and what was sent would be lost (STDSOCKET-27).
    void drop(Stream& stream) {
        std::size_t turn = 0;
        while (turn < options_.turn_bytes && !stream.read_over && stream.phase == Stream::Phase::up) {
            const auto count = ::recv(stream.socket.get(), dropped_.data(), dropped_.size(), 0);
            if (count > 0) {
                turn += static_cast<std::size_t>(count);
            } else if (count == 0) {
                stream.read_over = true;
            } else if (would_wait(errno)) {
                return;
            } else if (errno != EINTR) {
                lost(stream, errno, false);
            }
        }
    }

    // ---- What goes ----

    void write(Stream& stream) {
        std::size_t wrote = 0;
        // After one that took only a part another try says that the system is full. Where the
        // turn is used up, that try is the next turn's: the other streams come first.
        bool partly = false;
        while (!stream.unsent.empty() && !stream.blocked && wrote < options_.turn_bytes) {
            blocks_.clear();
            std::size_t asked = 0;
            const auto limit = options_.turn_bytes - wrote;
            for (auto& each : stream.unsent) {
                each.prepare(limit - asked);
                std::size_t at = each.at;
                for (std::size_t block = each.block; block < each.part.blocks.size(); ++block) {
                    if (blocks_.size() == options_.write_blocks || asked == limit) break;
                    const auto bytes = each.part.blocks[block].substr(std::exchange(at, 0), limit - asked);
                    // `sendmsg` only reads them.
                    if (bytes.empty()) continue;
                    blocks_.push_back({const_cast<char*>(bytes.data()), bytes.size()});
                    asked += bytes.size();
                }
                if (each.next < each.data.size || blocks_.size() == options_.write_blocks || asked == limit) break;
            }
            msghdr message{};
            message.msg_iov = blocks_.data();
            message.msg_iovlen = static_cast<decltype(message.msg_iovlen)>(blocks_.size());
            const auto count = ::sendmsg(stream.socket.get(), &message, no_signal);
            if (count <= 0) {
                if (count < 0 && errno == EINTR) continue;
                // One that takes nothing of some bytes is full too.
                if (count == 0 || would_wait(errno)) {
                    stream.blocked = true;
                    stream.try_at = current_time() + options_.write_again;
                    place(TcpPlace::full, stream.number);
                    break;
                }
                return lost(stream, errno, true);
            }
            wrote += static_cast<std::size_t>(count);
            partly = static_cast<std::size_t>(count) < asked;
            // Another cycle can start while the next range is being prepared.
            // Its limit excludes bytes already taken by the system (STDSOCKET-5).
            mailbox_->written(stream.number, static_cast<std::size_t>(count));
            advance(stream, static_cast<std::size_t>(count));
        }
        if (partly && !stream.blocked) again_ = true;
        if (wrote > 0) {
            stream.unsent_bytes -= wrote;
            begin_to_wait(stream);
            place(TcpPlace::wrote, stream.number);
        }
        if (stream.unsent.empty() && !stream.shut && (stream.end_asked || stream.finishing)) {
            if (::shutdown(stream.socket.get(), SHUT_WR) != 0) return lost(stream, errno, true);
            stream.shut = true;
            stream.drain_until = current_time() + options_.drain_time;
        }
    }

    // `count` bytes are with the system. Empty blocks go with those before them.
    static void advance(Stream& stream, std::size_t count) {
        while (!stream.unsent.empty()) {
            Writing& first = stream.unsent.front();
            while (first.block < first.part.blocks.size()) {
                const auto left = first.part.blocks[first.block].size() - first.at;
                if (count < left) {
                    first.at += count;
                    return;
                }
                count -= left;
                ++first.block;
                first.at = 0;
            }
            if (first.next < first.data.size) return;
            stream.unsent.pop_front();
        }
    }

    // Whether it closes once what waits is written.
    static bool closes(const Stream& stream) {
        return stream.finishing || (stream.end_asked && stream.end_given);
    }

    // ---- One turn ----

    // What the time, the program and the system's last word allow of each stream.
    void work(bool room) {
        const auto now = current_time();
        for (auto& [number, stream] : streams_) {
            // A single write can cross both marks. Report the high mark before
            // writing and check the low mark afterwards (STDSOCKET-21).
            if (!stream.pressed) press(stream);
            advance_to(stream, now);
            if (stream.failure && nobody_receives(stream)) drop_held(stream);
        }
        // A `true` goes ahead of the bytes of every stream (STDSOCKET-21).
        for (auto& [number, stream] : streams_) press(stream);
        // Only form a data piece for an available handoff. Start after
        // the last winner so a busy reader cannot monopolise the slot.
        auto next = streams_.upper_bound(last_piece_);
        for (auto left = streams_.size(); left > 0; --left) {
            if (next == streams_.end()) next = streams_.begin();
            deliver((next++)->second, room);
        }
        std::erase_if(streams_, [this](const auto& each) {
            const Stream& stream = each.second;
            if (!stream.over || stream.phase != Stream::Phase::released || stream.counted) return false;
            carried_.claims->forget(stream.number);
            return true;
        });
    }

    void advance_to(Stream& stream, Time now) {
        switch (stream.phase) {
        case Stream::Phase::released:
            return;
        case Stream::Phase::failed:
            take_arrived(stream);
            return;
        case Stream::Phase::searching:
            if (now >= stream.until) connect_failed(stream, "its address was not found in time");
            return;
        case Stream::Phase::connecting:
            if (stream.socket) {
                if (now < stream.address_until) return;
                // Looked at once more: a connection that was made meanwhile is taken.
                if (answered(stream.socket.get())) {
                    if (take_answer(stream, socket_error(stream.socket.get()))) break;
                } else {
                    stream.why = numbers_of(stream.addresses[stream.next - 1]).host + " did not answer in time";
                    stream.socket = Descriptor();
                }
            }
            ask_next(stream);
            break;
        case Stream::Phase::up:
            break;
        }
        if (stream.phase != Stream::Phase::up) return;

        if (!stream.unsent.empty()) {
            // At a side that reads slowly the system may say for half a minute that it can
            // take nothing, and a try succeeds (STDSOCKET-27).
            if (closes(stream) && now >= stream.try_at) stream.blocked = false;
            if (closes(stream) && now >= stream.moved + options_.no_progress) {
                write(stream);
                if (stream.phase == Stream::Phase::up && now >= stream.moved + options_.no_progress) {
                    output_.log("std.socket: " + stream.place + " takes nothing, and " +
                                byte_count(stream.unsent_bytes) + " bytes for it are dropped");
                    release(stream, true);
                    end(stream);
                    return;
                }
            } else if (!stream.noticed && now >= stream.moved + options_.notice_after) {
                stream.noticed = true;
                output_.log("std.socket: " + stream.place + " has taken nothing for " +
                            std::to_string(std::chrono::duration_cast<std::chrono::seconds>(
                                               options_.notice_after).count()) +
                            " seconds, and " + byte_count(stream.unsent_bytes) + " bytes wait for it");
            }
        }
        if (stream.phase == Stream::Phase::up && !stream.shut) write(stream);
        if (stream.phase == Stream::Phase::up && stream.shut && stream.finishing) {
            end(stream);
            if (stream.read_over || now >= stream.drain_until) release(stream, false);
        }
    }

    void press(Stream& stream) {
        if (stream.over || (stream.failure && gives_the_failure(stream))) return;
        const auto waiting = stream.unsent_bytes;
        const bool pressed = waiting > static_cast<std::size_t>(options_.pressure_low_mark) &&
                             (stream.pressed ||
                              waiting >= static_cast<std::size_t>(options_.pressure_high_mark));
        if (pressed == stream.pressed) return;
        if (pressed && sender_.joinable()) {
            if (auto piece = mailbox_->before_pressure()) defer(std::move(*piece));
        }
        stream.pressed = pressed;
        if (pressed && stream.pending_high) {
            // Nothing observed the intervening low. Reuse the original
            // token so its release acknowledges the current pressure.
            news_.erase(stream.pending_low);
            --stream.pending_lows;
            mailbox_->word(stream.number, stream.pending_high);
            return;
        }
        const std::uint64_t word = pressed ? ++last_word_ : 0;
        mailbox_->word(stream.number, word);
        TcpNews news = news_of(stream.number);
        news.pressure = pressed;
        if (pressed) {
            stream.pending_high = word;
            ++telling_;
            news.token = std::make_shared<Token>(mailbox_, nullptr, LetGo{stream.number, 0}, word);
        }
        news_.push_back(std::move(news));
        if (!pressed) {
            ++stream.pending_lows;
            if (stream.pending_high) stream.pending_low = std::prev(news_.end());
        }
    }

    static bool gives_the_failure(const Stream& stream) {
        return !stream.piece_out && stream.held.empty();
    }

    void defer(TcpNews&& piece) {
        if (auto* stream = find(piece.stream)) stream->deferred.emplace(std::move(piece));
    }

    // Alternate data and control when both are ready. A piece cannot
    // pass its own opening or an earlier update for the same stream.
    bool can_give_data(const Stream& stream, bool room) const {
        if (!room || !stream.receiving || stream.paused || telling_) return false;
        if (!sender_.joinable()) return true;
        return (data_turn_ || news_.empty()) && stream.after_open <= last_open_ && !stream.pending_lows;
    }

    void deliver(Stream& stream, bool& room) {
        if (stream.over || (stream.finishing && !stream.failure)) return;
        if (stream.piece_out) {
            if (stream.deferred && can_give_data(stream, room)) {
                news_.push_front(std::move(*stream.deferred));
                stream.deferred.reset();
                last_piece_ = stream.number;
                room = false;
            }
        } else if (stream.held.empty()) {
            if (stream.read_over && !stream.end_given &&
                (!stream.failure || (!stream.finishing && !nobody_receives(stream)))) {
                give_piece(stream, {{}, true});
            }
            if (stream.failure) {
                TcpNews news = news_of(stream.number);
                news.failure = *stream.failure;
                if (std::exchange(stream.pressed, false)) news.pressure = false;
                news_.push_back(std::move(news));
                end(stream);
            }
        } else if (can_give_data(stream, room)) {
            if (sender_.joinable()) {
                last_piece_ = stream.number;
                room = false;
            }
            TcpPiece piece;
            std::size_t size = 0;
            while (!stream.held.empty() && size + stream.held.front().size <= options_.max_piece) {
                size += stream.held.front().size;
                piece.blocks.push_back(std::move(stream.held.front()));
                stream.held.pop_front();
            }
            stream.held_bytes -= size;
            stream.piece_out = true;
            piece.last = stream.held.empty() && stream.read_over && !stream.end_given;
            give_piece(stream, std::move(piece), size);
        }
        // Both sides have ended (STDSOCKET-11).
        if (stream.end_given && stream.shut && !stream.failure) {
            release(stream, false);
            end(stream);
        }
    }

    void mark_end(Stream& stream) {
        stream.end_given = true;
        if (stream.end_asked) begin_to_wait(stream);
    }

    void give_piece(Stream& stream, TcpPiece&& piece, std::size_t size = 0) {
        TcpNews news = news_of(stream.number);
        // A last piece with bytes can still be retracted until claim.
        const bool retractable = size && sender_.joinable();
        if (piece.last && !retractable) mark_end(stream);
        news.piece = std::move(piece);
        if (size > 0) {
            news.token = std::make_shared<Token>(mailbox_, carried_.claims, LetGo{stream.number, size}, 0);
        }
        if (retractable) news_.push_front(std::move(news));
        else news_.push_back(std::move(news));
    }

    // ---- The wait ----

    // One call of `poll` for all: macOS has it as Linux does. What is looked at is written
    // anew each time, which is little beside a cycle for `max_connections` streams.
    void wait() {
        looked_.clear();
        looked_.push_back({mailbox_->descriptor(), POLLIN, 0});
        const auto now = current_time();
        Time until = std::exchange(again_, false) ? now : never;
        const bool asks = now >= breaks_at_;
        if (!asks) until = std::min(until, breaks_at_);
        looked_.push_back({asks ? breaks_.descriptor() : -1, POLLIN, 0});
        const std::size_t first = looked_.size();
        for (auto& [number, stream] : streams_) {
            const Looking looking = looking_of(stream, until);
            if (looking == Looking::no) continue;
            looked_.push_back({stream.socket.get(), static_cast<short>(looking), 0});
            streams_looked_.push_back(&stream);
        }
        // A closed incoming stream keeps its admission slot through the
        // offer of its removal. Unrelated output never gates a listener.
        if (can_accept()) {
            if (now >= accept_at_) {
                for (const auto& [number, listener] : listeners_) {
                    for (const auto& socket : listener.sockets) {
                        looked_.push_back({socket.get(), POLLIN, 0});
                        listeners_looked_.push_back(&listener);
                    }
                }
            } else if (!listeners_.empty()) {
                until = std::min(until, accept_at_);
            }
        }

        int timeout = -1;
        if (until <= now) {
            timeout = 0;
        } else if (until != never && !options_.manual_time) {
            const auto left = std::chrono::ceil<std::chrono::milliseconds>(until - now).count();
            timeout = static_cast<int>(std::clamp<long long>(left, 0, 3'600'000));
        }
        place(TcpPlace::waiting);
        const int count = ::poll(looked_.data(), static_cast<nfds_t>(looked_.size()), timeout);
        // After a signal nothing is known of any.
        if (count > 0) {
            for (std::size_t at = 0; at < streams_looked_.size(); ++at) {
                if (const short seen = looked_[first + at].revents; seen != 0) see(*streams_looked_[at], seen);
            }
            // One that was closed just now is told of no more.
            if (looked_[first - 1].revents != 0) {
                const int failed = breaks_.take([this](std::int64_t number, int error) {
                    const auto found = streams_.find(number);
                    if (found != streams_.end()) lost(found->second, error, false);
                });
                if (failed != 0) {
                    if (std::exchange(breaks_at_, current_time() + options_.breaks_again) == Time::min()) {
                        output_.log("std.socket: the system does not say which connections broke: " +
                                    text_of(failed));
                    }
                }
            }
            for (std::size_t at = 0; at < listeners_looked_.size(); ++at) {
                const pollfd& looked = looked_[first + streams_looked_.size() + at];
                if (looked.revents != 0) accept(*listeners_looked_[at], looked.fd);
            }
        }
        streams_looked_.clear();
        listeners_looked_.clear();
    }

    // The events of `poll` that a stream waits for. `breaks`: that the connection breaks, and
    // nothing else, where `poll` tells of that.
    enum class Looking : int { no = -1, breaks = 0 };

    static void sooner(Time& until, Time than) { until = std::min(until, than); }

    Looking looking_of(const Stream& stream, Time& until) const {
        switch (stream.phase) {
        case Stream::Phase::failed:  // they are there, and wait for room
        case Stream::Phase::released:
            return Looking::no;
        case Stream::Phase::searching:
            sooner(until, stream.until);
            return Looking::no;
        case Stream::Phase::connecting:
            sooner(until, stream.address_until);
            return static_cast<Looking>(POLLOUT);
        case Stream::Phase::up:
            break;
        }
        int events = 0;
        if (reads(stream) || looks(stream) || (stream.finishing && !stream.read_over)) events |= POLLIN;
        if (!stream.unsent.empty()) {
            events |= POLLOUT;
            if (closes(stream)) {
                sooner(until, std::min(stream.try_at, stream.moved + options_.no_progress));
            } else if (!stream.noticed) {
                sooner(until, stream.moved + options_.notice_after);
            }
        }
        if (stream.over) sooner(until, stream.drain_until);
        if (events != 0) return static_cast<Looking>(events);
        if (Breaks::told_by_poll && !stream.quiet) return Looking::breaks;
        if (stream.quiet) place(TcpPlace::quiet, stream.number);
        return Looking::no;
    }

    // What the system told of one stream.
    void see(Stream& stream, short seen) {
        if (stream.phase == Stream::Phase::connecting) {
            // Else the next address is asked in the next turn.
            take_answer(stream, socket_error(stream.socket.get()));
            return;
        }
        if ((seen & POLLOUT) != 0) stream.blocked = false;
        const bool comes = (seen & POLLIN) != 0;
        const bool broken = (seen & (POLLERR | POLLHUP | POLLNVAL)) != 0;
        if (stream.finishing) {
            if (comes || broken) drop(stream);
        } else if (reads(stream)) {
            if (comes || broken) read(stream);
        } else if ((comes || broken) && looks(stream)) {
            look(stream);
        } else if (broken && Breaks::told_by_poll) {
            if (const int error = socket_error(stream.socket.get()); error != 0) {
                lost(stream, error, false);
            } else {
                stream.quiet = true;
            }
        }
    }

    const TcpSocketsOptions& options_;
    TcpSocketsOutput& output_;
    Carried& carried_;
    const std::shared_ptr<Mailbox> mailbox_;
    Breaks breaks_;

    std::map<std::int64_t, Stream> streams_;
    std::map<TcpAddress, std::int64_t> by_address_;
    std::map<std::int64_t, Listener> listeners_;
    std::int64_t last_listener_ = 0;
    std::int64_t counted_ = 0;     // the streams that count against `max_connections`
    std::uint64_t last_word_ = 0;  // of a `true`
    std::size_t telling_ = 0;      // each `true` whose token is out (STDSOCKET-21)
    Time accept_at_ = Time::min();
    Time breaks_at_ = Time::min();
    bool again_ = false;           // a write goes on in the next turn, without a wait
    std::map<TcpAddress, std::list<TcpNews>::iterator> failed_listeners_;
    std::set<std::int64_t> incoming_;
    std::int64_t last_open_ = 0;
    bool data_turn_ = false;
    std::int64_t last_piece_ = 0;
    std::list<TcpNews> news_;
    std::thread sender_;

    // Kept only for their memory.
    TcpBlock spare_;
    std::vector<char> dropped_;
    std::vector<iovec> blocks_;
    std::vector<pollfd> looked_;
    std::vector<Stream*> streams_looked_;
    std::vector<const Listener*> listeners_looked_;

    std::thread thread_;  // from `begin` to `end`: it uses all of the above
};

TcpSockets::TcpSockets(TcpSocketsOptions options, TcpSocketsOutput& output)
    : options_(std::move(options)), output_(output), carried_(std::make_unique<Carried>(options_)) {}

TcpSockets::~TcpSockets() {
    if (run_) run_->end();
}

std::optional<std::string> TcpSockets::refusal(const TcpSocketsOptions& options) {
    if (options.pressure_low_mark < 0) return "pressure_low_mark is below zero";
    if (options.pressure_low_mark >= options.pressure_high_mark) {
        return "pressure_low_mark is not below pressure_high_mark";
    }
    if (options.pressure_high_mark > options.max_unsent) return "pressure_high_mark is above max_unsent";
    if (options.max_queued_bytes < 1) return "max_queued_bytes is below 1";
    if (options.max_connections < 1) return "max_connections is below 1";
    // With none of these nothing would ever be done.
    if (options.max_piece < 1) return "max_piece is below 1";
    if (options.plain_buffer < 1) return "plain_buffer is below 1";
    if (options.turn_bytes < 1) return "turn_bytes is below 1";
    if (options.write_blocks < 1) return "write_blocks is below 1";
    if (options.max_searches < 1) return "max_searches is below 1";
    if (options.break_events < 1) return "break_events is below 1";
    return std::nullopt;
}

void TcpSockets::start() {
    if (const auto why = refusal(options_)) throw std::invalid_argument("std.socket: " + *why);
    if (run_) run_->end();
    if (run_) run_->hand_over();
    run_.reset();
    run_ = std::make_unique<Run>(options_, output_, *carried_);
    try {
        run_->begin();
    } catch (...) {
        run_.reset();  // nothing would take what is sent
        throw;
    }
}

void TcpSockets::send(TcpCommands commands) {
    if (run_) run_->send(std::move(commands));
}

void TcpSockets::stop() {
    if (run_) run_->stop();
}

}  // namespace hgl_std
