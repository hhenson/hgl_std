#include "std/tcp_client.hpp"

#include "std/line_reader.hpp"

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <deque>
#include <mutex>
#include <optional>
#include <string_view>
#include <system_error>
#include <thread>
#include <utility>

#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <unistd.h>

namespace hgl_std {
// Named, because socket.cpp includes this file: a class of an unnamed namespace in a
// member of TcpClient::Run would then be warned of (-Wsubobject-linkage).
namespace tcp_detail {

using Clock = std::chrono::steady_clock;

// A write to a broken connection gives an error and raises no SIGPIPE. macOS has no such
// flag: there it is an option of the socket (`open_socket`).
#ifdef MSG_NOSIGNAL
constexpr int no_signal = MSG_NOSIGNAL;
#else
constexpr int no_signal = 0;
#endif

constexpr std::size_t read_size = 65'536;
constexpr std::size_t write_size = 65'536;  // a longer line is written whole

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

// Ends a thread's `wait`. Change the state first and then `say`; the thread `clear`s
// first and then looks at the state, so no change is missed.
class Wake {
public:
    Wake() {
        int ends[2];
        if (::pipe(ends) != 0) {
            error_ = errno;
            return;
        }
        read_ = Descriptor(ends[0]);
        write_ = Descriptor(ends[1]);
        set_flags(ends[0]);
        set_flags(ends[1]);
    }

    int error() const { return error_; }
    int descriptor() const { return read_.get(); }

    void say() const {
        const char byte = 0;
        ssize_t count = 0;
        do {
            count = ::write(write_.get(), &byte, 1);
        } while (count < 0 && errno == EINTR);
        // Any other failure is a full pipe, which wakes as well.
    }
    void clear() const {
        char bytes[64];
        while (::read(read_.get(), bytes, sizeof bytes) > 0) {
        }
    }

private:
    Descriptor read_;
    Descriptor write_;
    int error_ = 0;
};

enum class Woken { wake, socket, late };

// Waits for `wake`, for the socket where it is not -1, or until the time.
Woken wait(const Wake& wake, int socket, short events,
           std::optional<Clock::time_point> until = std::nullopt) {
    for (;;) {
        int timeout = -1;
        if (until) {
            const auto left = std::chrono::ceil<std::chrono::milliseconds>(*until - Clock::now());
            if (left.count() <= 0) return Woken::late;
            timeout = static_cast<int>(std::min<long long>(left.count(), 3'600'000));
        }
        pollfd looked[2] = {{wake.descriptor(), POLLIN, 0}, {socket, events, 0}};
        if (::poll(looked, 2, timeout) <= 0) continue;  // a signal, or the time
        return looked[1].revents != 0 ? Woken::socket : Woken::wake;
    }
}

std::string text_of(int error) { return std::generic_category().message(error); }

bool would_wait(int error) { return error == EAGAIN || error == EWOULDBLOCK; }

struct Address {
    sockaddr_storage address{};
    socklen_t length = 0;
    int family = 0;
    int protocol = 0;

    const sockaddr* get() const { return reinterpret_cast<const sockaddr*>(&address); }

    std::string text() const {
        char name[NI_MAXHOST];
        if (::getnameinfo(get(), length, name, sizeof name, nullptr, 0, NI_NUMERICHOST) != 0) {
            return "an address";
        }
        return name;
    }
};

// What `getaddrinfo` finds. It can be neither cancelled nor given a time, so it runs on a
// thread that nothing waits for, and that holds this and nothing of the client.
struct Resolution {
    explicit Resolution(std::shared_ptr<Wake> to) : wake(std::move(to)) {}

    const std::shared_ptr<Wake> wake;
    std::mutex mutex;
    bool done = false;  // under `mutex`, as the rest
    std::vector<Address> found;
    std::string error;  // why there is none
};

void resolve(const std::shared_ptr<Resolution>& to, const std::string& host, std::int64_t port,
             const std::function<void(TcpEvent)>& on_event) {
    if (on_event) on_event(TcpEvent::resolving);
    addrinfo hints{};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    addrinfo* first = nullptr;
    const int code = ::getaddrinfo(host.c_str(), std::to_string(port).c_str(), &hints, &first);
    std::string error;
    if (code != 0) error = code == EAI_SYSTEM ? text_of(errno) : ::gai_strerror(code);
    std::vector<Address> found;
    for (const addrinfo* next = first; next != nullptr; next = next->ai_next) {
        if (next->ai_addrlen > sizeof(sockaddr_storage)) continue;
        Address address;
        std::memcpy(&address.address, next->ai_addr, next->ai_addrlen);
        address.length = static_cast<socklen_t>(next->ai_addrlen);
        address.family = next->ai_family;
        address.protocol = next->ai_protocol;
        found.push_back(address);
    }
    if (first != nullptr) ::freeaddrinfo(first);
    if (code == 0 && found.empty()) error = "the host has no address";
    {
        const std::lock_guard lock(to->mutex);
        to->done = true;
        to->found = std::move(found);
        to->error = std::move(error);
    }
    to->wake->say();
}

// How many questions in a row stay without an answer before the connection is broken: with
// the wait before the first, ten times `keep_alive` (STDSOCKET-16).
constexpr int keep_alive_tries = 9;

// The system asks, and the other side's system answers. It counts in whole seconds, and
// Linux takes no more than 32,767 of them.
void set_keep_alive(int socket, std::chrono::microseconds every) {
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
    ::setsockopt(socket, IPPROTO_TCP, TCP_KEEPCNT, &keep_alive_tries, sizeof keep_alive_tries);
    ::setsockopt(socket, SOL_SOCKET, SO_KEEPALIVE, &on, sizeof on);
}

Descriptor open_socket(const Address& address,
                       std::optional<std::chrono::microseconds> keep_alive) {
    Descriptor socket(::socket(address.family, SOCK_STREAM, address.protocol));
    if (!socket) return socket;
    set_flags(socket.get());
    const int on = 1;
    ::setsockopt(socket.get(), IPPROTO_TCP, TCP_NODELAY, &on, sizeof on);  // STDSOCKET-14
    if (keep_alive) set_keep_alive(socket.get(), *keep_alive);
#ifdef SO_NOSIGPIPE
    ::setsockopt(socket.get(), SOL_SOCKET, SO_NOSIGPIPE, &on, sizeof on);
#endif
    return socket;
}

int socket_error(int socket) {
    int error = 0;
    socklen_t length = sizeof error;
    return ::getsockopt(socket, SOL_SOCKET, SO_ERROR, &error, &length) == 0 ? error : errno;
}

// Where nothing listens on a local port, the system may choose that same port for this
// side, and TCP then connects the socket to itself.
bool to_itself(int socket) {
    sockaddr_storage here{};
    sockaddr_storage there{};
    socklen_t here_length = sizeof here;
    socklen_t there_length = sizeof there;
    return ::getsockname(socket, reinterpret_cast<sockaddr*>(&here), &here_length) == 0 &&
           ::getpeername(socket, reinterpret_cast<sockaddr*>(&there), &there_length) == 0 &&
           here_length == there_length && std::memcmp(&here, &there, here_length) == 0;
}

}  // namespace tcp_detail

using namespace tcp_detail;

struct TcpClient::Run {
    Run(TcpClientOptions given, TcpClientOutput& to)
        : options(std::move(given)),
          output(to),
          place(options.host + " port " + std::to_string(options.port)),
          lines(options.max_line_length) {}

    const TcpClientOptions options;
    TcpClientOutput& output;
    const std::string place;

    std::thread reader;
    std::thread writer;  // joined by the reading thread
    // Set by `start` before there is a thread, and under `mutex`: a `send` of another
    // thread may still be under way, and wakes by a `Wakes` that it took under `mutex`.
    std::shared_ptr<Wake> reader_wake;
    std::shared_ptr<Wake> writer_wake;
    // Set by `start` before there is a thread.
    std::shared_ptr<Resolution> resolution;
    std::optional<TcpFailure> refused;  // the options, before any connection
    Clock::time_point deadline;

    // Held while the socket is read or written, which never waits. The system tells the
    // error of a broken connection once: the reader would take the end that it then sees
    // for the other side's, had the writer not noted the error by then. Taken before
    // `mutex`.
    std::mutex io;

    std::mutex mutex;
    // Under `mutex`.
    bool stopping = true;  // until the first `start`
    bool connected = false;
    bool shutdown_asked = false;
    bool writer_ended = false;  // this side has ended: every line is written
    std::size_t unsent = 0;     // the lines not wholly with the system yet
    std::deque<std::string> queue;
    std::optional<TcpFailure> failure;  // the first, for the reading thread to give

    // The reading thread's own, but for `socket`: the writing thread uses that once
    // `connected` is set, and has ended before it is closed.
    LineReader lines;
    std::vector<char> buffer;
    std::uint64_t line_count = 0;
    Descriptor socket;

    void event(TcpEvent what) const {
        if (options.on_event) options.on_event(what);
    }

    bool stopped() {
        const std::lock_guard lock(mutex);
        return stopping;
    }

    std::optional<TcpFailure> noted() {
        const std::lock_guard lock(mutex);
        return failure;
    }

    // The two wakes of one run, which stay while this names them.
    struct Wakes {
        std::shared_ptr<Wake> reader;
        std::shared_ptr<Wake> writer;

        void say() const {
            reader->say();
            writer->say();
        }
    };

    // Called under `mutex`, and said after it.
    Wakes both() const { return {reader_wake, writer_wake}; }

    // Keeps the failure for the reading thread to give, unless one came before it. No
    // line is sent from here on.
    void note(TcpFailure what) {
        Wakes wakes;
        {
            const std::lock_guard lock(mutex);
            if (stopping || failure) return;
            failure = std::move(what);
            wakes = both();
        }
        wakes.say();
    }

    void send(std::vector<std::string>&& given, bool shutdown) {
        Wakes wakes;
        {
            const std::lock_guard lock(mutex);
            if (stopping || failure) return;
            if (!given.empty() && shutdown_asked) {
                failure = TcpFailure{"std.socket.write",
                                     "a line was sent to " + place + " after the shutdown"};
            } else if (given.size() > options.max_unsent - unsent) {
                failure = TcpFailure{"std.socket.unsent_limit",
                                     "more than " + std::to_string(options.max_unsent) +
                                         " lines wait to be written to " + place};
            } else {
                unsent += given.size();
                for (auto& text : given) queue.push_back(std::move(text));
                shutdown_asked = shutdown_asked || shutdown;
            }
            wakes = both();
        }
        event(TcpEvent::sending);
        wakes.say();
    }

    // ---- The writing thread ----

    void write() {
        std::string batch;               // the lines being written, with their LFs
        std::vector<std::size_t> ends;   // where each ends in `batch`
        std::size_t sent = 0;            // how much of `batch` is with the system
        std::size_t whole = 0;           // how many of `ends` that covers
        for (;;) {
            writer_wake->clear();
            bool shutdown = false;
            {
                const std::lock_guard lock(mutex);
                if (stopping || failure) return;
                if (connected && batch.empty()) {
                    while (!queue.empty() && batch.size() < write_size) {
                        batch += queue.front();
                        batch += '\n';
                        ends.push_back(batch.size());
                        queue.pop_front();
                    }
                    shutdown = batch.empty() && shutdown_asked;
                }
            }
            if (shutdown) {
                end_writing();
                return;
            }
            if (batch.empty()) {
                wait(*writer_wake, -1, 0);
                continue;
            }

            ssize_t count = 0;
            int error = 0;
            {
                const std::lock_guard lock(io);
                count = ::send(socket.get(), batch.data() + sent, batch.size() - sent, no_signal);
                error = count < 0 ? errno : 0;
                if (error != 0 && error != EINTR && !would_wait(error)) {
                    note({"std.socket.write", "cannot write to " + place + ": " + text_of(error)});
                    return;
                }
            }
            if (error != 0) {
                if (would_wait(error)) wait(*writer_wake, socket.get(), POLLOUT);
                continue;
            }
            sent += static_cast<std::size_t>(count);
            const std::size_t before = whole;
            while (whole < ends.size() && ends[whole] <= sent) ++whole;
            {
                const std::lock_guard lock(mutex);
                unsent -= whole - before;
            }
            if (sent == batch.size()) {
                batch.clear();
                ends.clear();
                sent = 0;
                whole = 0;
                event(TcpEvent::written);
            }
        }
    }

    void end_writing() {
        {
            const std::lock_guard lock(io);
            if (::shutdown(socket.get(), SHUT_WR) != 0) {
                note({"std.socket.write",
                      "cannot end the writing to " + place + ": " + text_of(errno)});
                return;
            }
        }
        {
            const std::lock_guard lock(mutex);
            writer_ended = true;
        }
        reader_wake->say();
    }

    // ---- The reading thread ----
    // Each step below gives false where the client is done: it has failed, and has said
    // so, or it was stopped.

    // Waits for the writing thread, which has nothing to wait for once the client has
    // failed, was stopped, or has ended this side.
    void release() {
        if (writer.joinable()) writer.join();
        if (!socket) return;
        socket = Descriptor();
        event(TcpEvent::closed);
    }

    // The connection is released before the failure is given: a reset may start the
    // client again as soon as it is.
    bool fail(const TcpFailure& what) {
        note(what);  // ends the writing thread
        release();
        if (!stopped()) output.failed(what);
        return false;
    }

    bool connect_failed(const std::string& why) {
        return fail({"std.socket.connect", "cannot connect to " + place + ": " + why});
    }

    void give(std::string&& text) {
        ++line_count;
        if (!stopped()) output.line(std::move(text));
    }

    bool check(LineError error) {
        const auto line = [this] {
            return "line " + std::to_string(line_count + 1) + " from " + place;
        };
        switch (error) {
        case LineError::none:
            return true;
        case LineError::encoding:
            return fail({"std.socket.encoding", line() + " is not UTF-8"});
        case LineError::line_length:
            return fail({"std.socket.line_length", line() + " is longer than " +
                                                       std::to_string(options.max_line_length) +
                                                       " bytes"});
        }
        return true;
    }

    bool take(std::size_t count) {
        return check(lines.feed(std::string_view(buffer.data(), count),
                                [this](std::string&& text) { give(std::move(text)); }));
    }

    // A failure that another thread noted, after the complete lines that have arrived
    // (STDSOCKET-12). The count is taken once: the other side may never cease to send.
    bool fail_after_lines(const TcpFailure& what) {
        int arrived = 0;
        if (::ioctl(socket.get(), FIONREAD, &arrived) != 0) arrived = 0;
        while (arrived > 0 && !stopped()) {
            const auto count = ::recv(socket.get(), buffer.data(),
                                      std::min(buffer.size(), static_cast<std::size_t>(arrived)), 0);
            if (count < 0 && errno == EINTR) continue;
            if (count <= 0) break;
            if (!take(static_cast<std::size_t>(count))) return false;
            arrived -= static_cast<int>(count);
        }
        return fail(what);
    }

    // Waits for the addresses.
    bool find(std::vector<Address>& addresses) {
        for (;;) {
            reader_wake->clear();
            if (stopped()) return false;
            if (const auto what = noted()) return fail(*what);
            std::string error;
            bool done = false;
            {
                const std::lock_guard lock(resolution->mutex);
                done = resolution->done;
                addresses = resolution->found;
                error = resolution->error;
            }
            if (done) return addresses.empty() ? connect_failed(error) : true;
            if (wait(*reader_wake, -1, 0, deadline) == Woken::late) {
                return connect_failed("its address was not found in time");
            }
        }
    }

    enum class Tried { accepted, refused, done };

    Tried try_address(const Address& address, Clock::time_point until, std::string& why) {
        Descriptor tried = open_socket(address, options.keep_alive);
        if (!tried) {
            why = text_of(errno);
            return Tried::refused;
        }
        event(TcpEvent::connecting);
        int error = ::connect(tried.get(), address.get(), address.length) == 0 ? 0 : errno;
        const bool under_way = error == EINPROGRESS || error == EINTR;
        if (under_way) event(TcpEvent::asked);
        bool broken = false;
        while (under_way) {
            reader_wake->clear();
            if (stopped()) return Tried::done;
            if (const auto what = noted()) {
                fail(*what);
                return Tried::done;
            }
            const Woken woken = wait(*reader_wake, tried.get(), POLLOUT, until);
            if (woken == Woken::late) {
                why = address.text() + " did not answer in time";
                return Tried::refused;
            }
            if (woken == Woken::socket) {
                error = socket_error(tried.get());
                // A refusal is ECONNREFUSED. These two are of a connection that was made
                // and is broken already, whose lines may have arrived.
                broken = error == ECONNRESET || error == EPIPE;
                break;
            }
        }
        if (error == 0 && to_itself(tried.get())) error = ECONNREFUSED;
        if (error != 0 && !broken) {
            why = address.text() + ": " + text_of(error);
            return Tried::refused;
        }
        {
            const std::lock_guard lock(mutex);
            socket = std::move(tried);
            connected = true;
        }
        // The system has told this error and does not tell it again: noted, it is given
        // after the lines.
        if (broken) {
            note({"std.socket.read", "cannot read from " + place + ": " + text_of(error)});
        }
        writer_wake->say();
        return Tried::accepted;
    }

    // Each address in turn. One that never answers has an equal share of the time that is
    // left, so that those after it are tried too (STDSOCKET-7).
    bool connect() {
        if (refused) return fail(*refused);
        output.status(TcpStatus::connecting);
        std::vector<Address> addresses;
        if (!find(addresses)) return false;
        std::string why;
        for (std::size_t at = 0; at < addresses.size(); ++at) {
            const auto now = Clock::now();
            const auto share = (deadline - now) / static_cast<std::int64_t>(addresses.size() - at);
            switch (try_address(addresses[at], now + share, why)) {
            case Tried::accepted:
                if (stopped()) return false;
                output.status(TcpStatus::connected);
                event(TcpEvent::connected);
                return true;
            case Tried::refused:
                break;
            case Tried::done:
                return false;
            }
        }
        return connect_failed(why);
    }

    // Gives the lines until the other side ends (STDSOCKET-9).
    bool read_to_end() {
        for (;;) {
            reader_wake->clear();
            if (stopped()) return false;
            if (const auto what = noted()) return fail_after_lines(*what);
            ssize_t count = 0;
            int error = 0;
            {
                const std::lock_guard lock(io);
                count = ::recv(socket.get(), buffer.data(), buffer.size(), 0);
                error = count < 0 ? errno : 0;
            }
            if (count > 0) {
                if (!take(static_cast<std::size_t>(count))) return false;
            } else if (count == 0) {
                if (noted()) continue;  // no end: the connection is broken (`io`)
                if (!check(lines.finish([this](std::string&& text) { give(std::move(text)); }))) {
                    return false;
                }
                if (stopped()) return false;
                output.end();
                return true;
            } else if (would_wait(error)) {
                event(TcpEvent::read);
                wait(*reader_wake, socket.get(), POLLIN);
            } else if (error != EINTR) {
                return fail({"std.socket.read", "cannot read from " + place + ": " + text_of(error)});
            }
        }
    }

    // The program can still send, and a send can still fail: also once both sides have
    // ended, where a line comes after the shutdown.
    void after_end() {
        bool watching = true;
        for (;;) {
            reader_wake->clear();
            bool ended = false;
            {
                const std::lock_guard lock(mutex);
                if (stopping) return;
                ended = writer_ended;
            }
            if (const auto what = noted()) {
                fail(*what);
                return;
            }
            if (ended && socket) {
                release();
                if (!stopped()) output.status(TcpStatus::not_connected);
            }
            // With no event asked for, only a broken connection wakes this, or one that
            // both sides have ended.
            const int watched = watching && socket ? socket.get() : -1;
            if (wait(*reader_wake, watched, 0) == Woken::socket) {
                watching = false;
                const std::lock_guard lock(io);
                if (const int error = socket_error(socket.get()); error != 0) {
                    note({"std.socket.write", "cannot write to " + place + ": " + text_of(error)});
                }
            }
        }
    }

    void read() {
        buffer.resize(read_size);
        if (connect() && read_to_end()) after_end();
        release();
    }

    // ---- The thread that starts and stops the client ----

    std::optional<TcpFailure> refusal() const {
        const auto because = [this](const std::string& why) {
            return TcpFailure{"std.socket.connect", "cannot connect to " + place + ": " + why};
        };
        if (options.port < 1 || options.port > 65'535) {
            return because("a port is from 1 to 65535");
        }
        // The system reads a name up to its first NUL, which would be another host's.
        if (options.host.empty() || options.host.find('\0') != std::string::npos) {
            return because("no host has this name");
        }
        if (options.connect_timeout <= std::chrono::microseconds::zero()) {
            return because("connect_timeout is not above zero");
        }
        if (options.keep_alive && *options.keep_alive <= std::chrono::microseconds::zero()) {
            return because("keep_alive is not above zero");
        }
        for (const auto& wake : {reader_wake, writer_wake}) {
            if (wake->error() != 0) return because(text_of(wake->error()));
        }
        return std::nullopt;
    }

    void join() {
        if (reader.joinable()) reader.join();
        if (writer.joinable()) writer.join();  // where there was no reading thread
    }

    void start() {
        join();
        // The threads of the run before are gone, but for one that still looks for an
        // address, which has a `Resolution` and a `Wake` of its own. Another thread may be
        // in `send`, which reads only what is under `mutex`.
        auto to_reader = std::make_shared<Wake>();
        auto to_writer = std::make_shared<Wake>();
        // A time of years, so that the sum below stays in the clock's range.
        const std::chrono::microseconds longest = std::chrono::hours(24 * 3'650);
        deadline = Clock::now() + std::min(options.connect_timeout, longest);
        lines.reset();
        line_count = 0;
        {
            const std::lock_guard lock(mutex);
            reader_wake = std::move(to_reader);
            writer_wake = std::move(to_writer);
            connected = false;
            shutdown_asked = false;
            writer_ended = false;
            unsent = 0;
            queue.clear();
            failure.reset();
            stopping = false;
        }
        refused = refusal();
        if (!refused) {
            resolution = std::make_shared<Resolution>(reader_wake);
            std::thread([to = resolution, host = options.host, port = options.port,
                         on_event = options.on_event] { resolve(to, host, port, on_event); })
                .detach();
        }
        // Without its pipe the writing thread would not wait, and there is nothing to write.
        if (!refused) writer = std::thread([this] { write(); });
        reader = std::thread([this] { read(); });
    }

    void stop() {
        Wakes wakes;
        {
            const std::lock_guard lock(mutex);
            if (stopping) return;
            stopping = true;
            wakes = both();
        }
        wakes.say();
    }
};

TcpClient::TcpClient(TcpClientOptions options, TcpClientOutput& output)
    : run_(std::make_unique<Run>(std::move(options), output)) {}

TcpClient::~TcpClient() {
    stop();
    run_->join();
}

void TcpClient::start() { run_->start(); }

void TcpClient::send(std::vector<std::string> lines, bool shutdown) {
    run_->send(std::move(lines), shutdown);
}

void TcpClient::stop() { run_->stop(); }

}  // namespace hgl_std
