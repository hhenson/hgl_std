// Tests of hgl_std::TcpSockets (hgl_std#102): the rules STDSOCKET-1 to STDSOCKET-29 of the
// page spec/socket.md, as far as the socket keeps them.
//
// With no arguments, run the scripted tests. With --live, run the tests that use loopback
// peers or let real time pass (STD-30). A test name selects it alone.
// `Program` takes what the socket gives on a thread of its own and checks the order.
//
// Build and run from the repository's top, with a C++20 compiler and nothing else:
//   g++ -std=c++20 -I native/hgraph native/hgraph/std/tcp_sockets.cpp
//       tests/native/hgraph/std/tcp_sockets_test.cpp -o tcp_sockets_test && ./tcp_sockets_test
#include "std/tcp_sockets.hpp"

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <condition_variable>
#include <csignal>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <functional>
#include <iterator>
#include <limits>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#include <fcntl.h>
#ifdef __APPLE__
#include <ifaddrs.h>
#endif
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

using namespace hgl_std;
using namespace std::chrono_literals;
using namespace std::string_literals;

namespace {

constexpr std::size_t KiB = 1'024;
constexpr std::size_t MiB = 1'024 * KiB;

std::atomic<int> failures{0};
const char* now_running = "";

#define CHECK(condition)                                                          \
    do {                                                                          \
        if (!(condition)) {                                                       \
            std::fprintf(stderr, "%s:%d: %s: failed: %s\n", __FILE__, __LINE__,   \
                         now_running, #condition);                                \
            ++failures;                                                           \
        }                                                                         \
    } while (false)

// A call of the system that the test cannot go on without.
void need(bool done, const char* what) {
    if (done) return;
    std::perror(what);
    std::exit(1);
}

#ifdef __APPLE__
// Whether a call failed because this program may not use the address. A sandbox on macOS may
// allow those of localhost alone, and answers EPERM for all others. What needs an address that
// nobody has is left out there, and a line says so.
bool is_left_out(int error, const std::string& what) {
    if (error != EPERM) return false;
    std::printf("tcp_sockets: %s: left out, as the system does not permit it: %s\n", now_running, what.c_str());
    std::fflush(stdout);
    return true;
}
#endif

// Something one thread waits for and another says.
class Signal {
public:
    void say() {
        const std::lock_guard lock(mutex_);
        said_ = true;
        changed_.notify_all();
    }
    void wait() {
        std::unique_lock lock(mutex_);
        changed_.wait(lock, [this] { return said_; });
    }
    bool within(std::chrono::seconds timeout) {
        std::unique_lock lock(mutex_);
        return changed_.wait_for(lock, timeout, [this] { return said_; });
    }
private:
    std::mutex mutex_;
    std::condition_variable changed_;
    bool said_ = false;
};

// ---- Bytes ----

constexpr std::size_t period = 65'536;

// Every value is among them. A part that is lost, or moved by less than `period`, shows.
const std::string& two_periods() {
    static const std::string bytes = [] {
        std::string made(2 * period, '\0');
        for (std::size_t at = 0; at < made.size(); ++at) {
            made[at] = static_cast<char>(static_cast<unsigned char>((at + at / 256) % 256));
        }
        return made;
    }();
    return bytes;
}

std::string some_bytes(std::size_t size) {
    std::string bytes;
    while (bytes.size() < size) bytes += two_periods().substr(0, size - bytes.size());
    return bytes;
}

// The same operations on held test buffers as on the provider's bytes.
struct Bytes : TcpBlocks {
    std::size_t size() const {
        std::size_t total = 0;
        for (auto block : blocks) total += block.size();
        return total;
    }
    std::optional<std::string_view> one_block() const {
        if (blocks.size() == 1) return blocks.front();
        return {};
    }
    void each_block(auto read) const {
        for (auto block : blocks) read(block);
    }
    Bytes slice(std::size_t begin, std::size_t end) const {
        Bytes part;
        part.owner = owner;
        for (auto block : blocks) {
            if (begin < block.size()) part.blocks.push_back(block.substr(begin, end - begin));
            if (end <= block.size()) break;
            begin -= std::min(begin, block.size());
            end -= block.size();
        }
        return part;
    }
};

Bytes bytes_of(std::vector<std::string> blocks) {
    auto held = std::make_shared<const std::vector<std::string>>(std::move(blocks));
    Bytes data;
    for (const auto& block : *held) data.blocks.push_back(block);
    data.owner = std::move(held);
    return data;
}
TcpData data_of(std::vector<std::string> blocks) { return TcpData::share(bytes_of(std::move(blocks))); }
TcpData data_of(std::string bytes) { return data_of(std::vector{std::move(bytes)}); }

// ---- The other side ----

#ifdef MSG_NOSIGNAL
constexpr int no_signal = MSG_NOSIGNAL;
#else
constexpr int no_signal = 0;
#endif

// The other side of one connection. It reads and writes on the test's thread, or, with
// `sends` and `reads`, on threads of its own.
class Far {
public:
    explicit Far(int socket) : socket_(socket) {
        const int on = 1;
        need(::setsockopt(socket_, IPPROTO_TCP, TCP_NODELAY, &on, sizeof on) == 0, "TCP_NODELAY");
#ifdef SO_NOSIGPIPE
        need(::setsockopt(socket_, SOL_SOCKET, SO_NOSIGPIPE, &on, sizeof on) == 0, "SO_NOSIGPIPE");
#endif
    }
    ~Far() {
        if (socket_ >= 0) ::shutdown(socket_, SHUT_RDWR);
        let_read(true);
        join();
        if (socket_ >= 0) ::close(socket_);
    }
    Far(const Far&) = delete;
    Far& operator=(const Far&) = delete;

    // Whether all of it went.
    bool send(std::string_view bytes) {
        while (!bytes.empty()) {
            const auto count = ::send(socket_, bytes.data(), bytes.size(), no_signal);
            if (count < 0 && errno == EINTR) continue;
            if (count <= 0) return false;
            bytes.remove_prefix(static_cast<std::size_t>(count));
        }
        return true;
    }
    void end() { ::shutdown(socket_, SHUT_WR); }
    // Ends, and closes once the other side's system has all that was sent, and the end.
    void end_and_leave() {
        const linger wait{1, 60};
        need(::setsockopt(socket_, SOL_SOCKET, SO_LINGER, &wait, sizeof wait) == 0, "SO_LINGER");
        need(::close(std::exchange(socket_, -1)) == 0, "tcp_sockets: close");
    }

    // The next `size` bytes, or fewer where the connection ends or breaks.
    std::string read(std::size_t size) {
        std::string bytes(size, '\0');
        std::size_t at = 0;
        while (at < size) {
            const auto count = ::recv(socket_, bytes.data() + at, size - at, 0);
            if (count < 0 && errno == EINTR) continue;
            broken_ = count < 0;
            if (count <= 0) break;
            at += static_cast<std::size_t>(count);
        }
        bytes.resize(at);
        return bytes;
    }
    std::string read_to_end() {
        std::string bytes;
        for (;;) {
            const std::string next = read(period);
            bytes += next;
            if (next.size() < period) return bytes;
        }
    }
    // The same, up to a break behind bytes that this side has yet to read. macOS can lose the
    // reset of such a connection, and no system sends one twice: what this side sends then is
    // answered with another.
    std::string read_to_break() {
#ifdef __APPLE__
        const timeval wait{0, 500'000};
        // It fails where the break is there already, and is not needed then.
        ::setsockopt(socket_, SOL_SOCKET, SO_RCVTIMEO, &wait, sizeof wait);
        std::string bytes;
        do {
            bytes += read_to_end();
        } while (broken_ && errno == EAGAIN && send("."));
        return bytes;
#else
        return read_to_end();
#endif
    }
    bool broken() const { return broken_; }
    int descriptor() const { return socket_; }

    // Breaks the connection: the socket is sent a reset, and no end. Bytes it has not read
    // are lost to it on some systems, but not on Linux.
    void reset() {
        let_read(true);
        if (writer_.joinable() || reader_.joinable()) {
            ::shutdown(socket_, SHUT_RDWR);
            join();
        }
        const linger none{1, 0};
        need(::setsockopt(socket_, SOL_SOCKET, SO_LINGER, &none, sizeof none) == 0, "SO_LINGER");
        ::close(std::exchange(socket_, -1));
    }

    // ---- On its own threads ----

    // `some_bytes(size)`, and then the end. `then` runs behind it.
    void sends(std::size_t size, std::function<void()> then = {}) {
        writer_ = std::thread([this, size, then = std::move(then)] {
            std::size_t sent = 0;
            while (sent < size) {
                const auto most = std::min(period, size - sent);
                if (!send(std::string_view(two_periods()).substr(sent % period, most))) break;
                sent += most;
            }
            end();
            if (then) then();
        });
    }
    // All that comes, while it may. `repeats`: it is `some_bytes`.
    void reads(bool repeats = true) {
        reader_ = std::thread([this, repeats] {
            std::vector<char> bytes(period);
            for (;;) {
                {
                    std::unique_lock lock(mutex_);
                    changed_.wait(lock, [this] { return may_read_; });
                }
                const auto count = ::recv(socket_, bytes.data(), bytes.size(), 0);
                if (count < 0 && errno == EINTR) continue;
                const std::lock_guard lock(mutex_);
                if (count <= 0) {
                    over_ = true;
                    whole_end_ = count == 0;
                    changed_.notify_all();
                    return;
                }
                const auto size = static_cast<std::size_t>(count);
                if (repeats && std::memcmp(bytes.data(), two_periods().data() + got_ % period, size) != 0) {
                    right_ = false;
                }
                got_ += size;
                changed_.notify_all();
            }
        });
    }
    void let_read(bool may) {
        const std::lock_guard lock(mutex_);
        may_read_ = may;
        changed_.notify_all();
    }
    void wait_for_the_end() {
        std::unique_lock lock(mutex_);
        changed_.wait(lock, [this] { return over_; });
    }
    // Whether these bytes came, and then the end. It waits for them.
    bool has_all(std::size_t size) {
        wait_for_the_end();
        const std::lock_guard lock(mutex_);
        if (got_ != size) std::fprintf(stderr, "  %zu of %zu bytes came\n", got_, size);
        return got_ == size && right_ && whole_end_;
    }

private:
    void join() {
        if (writer_.joinable()) writer_.join();
        if (reader_.joinable()) reader_.join();
    }

    int socket_;
    std::atomic<bool> broken_{false};
    std::thread writer_;
    std::thread reader_;
    std::mutex mutex_;
    std::condition_variable changed_;
    bool may_read_ = true;
    std::size_t got_ = 0;
    bool right_ = true;
    bool over_ = false;
    bool whole_end_ = false;
};

struct Name {
    sockaddr_storage address{};
    socklen_t length = 0;

    Name(int family, int port) {
        if (family == AF_INET) {
            auto& four = reinterpret_cast<sockaddr_in&>(address);
            four.sin_family = AF_INET;
            four.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
            four.sin_port = htons(static_cast<std::uint16_t>(port));
            length = sizeof four;
        } else {
            auto& six = reinterpret_cast<sockaddr_in6&>(address);
            six.sin6_family = AF_INET6;
            six.sin6_addr = in6addr_loopback;
            six.sin6_port = htons(static_cast<std::uint16_t>(port));
            length = sizeof six;
        }
    }
    sockaddr* get() { return reinterpret_cast<sockaddr*>(&address); }
};

// A small one, so that what the system holds is little beside what the tests send.
void set_buffer(int socket) {
    const int size = 128 * KiB;
    need(::setsockopt(socket, SOL_SOCKET, SO_RCVBUF, &size, sizeof size) == 0, "SO_RCVBUF");
}

int new_socket(int family = AF_INET) {
    const int socket = ::socket(family, SOCK_STREAM, 0);
    need(socket >= 0, "tcp_sockets: socket");
    set_buffer(socket);
    return socket;
}

// Whether something listens there.
bool listens(int port) {
    Name to(AF_INET, port);
    const int socket = new_socket();
    const bool answered = ::connect(socket, to.get(), to.length) == 0;
    ::close(socket);
    return answered;
}

// A connection to the socket, which has it by the time this returns, or keeps it waiting.
std::unique_ptr<Far> far_to(std::int64_t port, int family = AF_INET) {
    Name to(family, static_cast<int>(port));
    const int socket = new_socket(family);
    need(::connect(socket, to.get(), to.length) == 0, "tcp_sockets: connect");
    return std::make_unique<Far>(socket);
}

// A port of the loopback address. While it does not listen, a connection is refused, and
// no other program can take the port.
class Peer {
public:
    explicit Peer(int port = 0) : socket_(new_socket()), name_(AF_INET, port) {
        need(::bind(socket_, name_.get(), name_.length) == 0, "tcp_sockets: bind");
        need(::getsockname(socket_, name_.get(), &name_.length) == 0, "tcp_sockets: getsockname");
    }
    ~Peer() {
        ::close(socket_);
    }
    Peer(const Peer&) = delete;
    Peer& operator=(const Peer&) = delete;

    void listen(int waiting = 64) { need(::listen(socket_, waiting) == 0, "tcp_sockets: listen"); }
    int port() const { return ntohs(reinterpret_cast<const sockaddr_in&>(name_.address).sin_port); }
    const std::string& host() const { return host_; }
    TcpAddress address() const { return {host_, port()}; }

    std::unique_ptr<Far> accept() {
        const int socket = ::accept(socket_, nullptr, nullptr);
        need(socket >= 0, "tcp_sockets: accept");
        return std::make_unique<Far>(socket);
    }

    // Has the next connection to `address()` not answered. Linux leaves one waiting that finds
    // the queue full. With backlog zero it takes one connection. macOS resets
    // the next connection at once, but lets one
    // wait that asks an address behind 127.0.0.1 which no interface has: nobody can answer
    // there. It gives them to nobody by itself, but a user can. False where macOS does not
    // permit such an address: what needs it is left out.
    [[nodiscard]] bool never_answers() {
#ifdef __APPLE__
        ifaddrs* first = nullptr;
        need(::getifaddrs(&first) == 0, "tcp_sockets: getifaddrs");
        std::set<in_addr_t> taken;
        for (const ifaddrs* each = first; each != nullptr; each = each->ifa_next) {
            if (each->ifa_addr == nullptr || each->ifa_addr->sa_family != AF_INET) continue;
            taken.insert(ntohl(reinterpret_cast<const sockaddr_in*>(each->ifa_addr)->sin_addr.s_addr));
        }
        ::freeifaddrs(first);
        in_addr_t nobody = INADDR_LOOPBACK + 1;
        while (taken.count(nobody) > 0) ++nobody;
        need(nobody < INADDR_LOOPBACK + 254, "tcp_sockets: every address of 127.0.0 is taken");
        host_ = "127.0.0." + std::to_string(nobody - INADDR_LOOPBACK + 1);
        reinterpret_cast<sockaddr_in&>(name_.address).sin_addr.s_addr = htonl(nobody);
        const int socket = new_socket();
        need(::fcntl(socket, F_SETFL, O_NONBLOCK) == 0, "tcp_sockets: fcntl");
        const int error = ::connect(socket, name_.get(), name_.length) == 0 ? 0 : errno;
        const bool left_out = is_left_out(error, "a connection to " + host_);
        ::close(socket);
        return !left_out;
#else
        listen(0);
        filling_ = far_to(port());
        return true;
#endif
    }

private:
    int socket_;
    Name name_;
    std::string host_ = "127.0.0.1";
    std::unique_ptr<Far> filling_;
};

// ---- The run ----

using Said = std::vector<std::string>;

// What a stream has told the program, in order: `opened`, `accepted`, `not listening`, `ok`
// with bytes (those that follow each other join), `end`, `err CODE`, `true`, `false`, `over`.
struct Told {
    Said said;
    std::string data;       // the first MiB of it
    std::size_t bytes = 0;
    std::string message;    // of the failure
    TcpAddress address;     // of `opened` or `accepted`
    TcpAddress on;          // of `accepted`
    std::optional<std::int64_t> attempt;
    std::shared_ptr<const void> key;
    bool pressed = false;
    int presses = 0;        // how often `true`
    bool ended = false;
    bool failed = false;
    bool over = false;

    std::size_t wrote_ok = 0;  // of `data`, in the last `ok`
};

// The scripted traces name streams from one in each independent program.
class ScriptedSockets : public TcpSockets {
public:
    ScriptedSockets(TcpSocketsOptions options, TcpSocketsOutput& output)
        : TcpSockets(numbered(std::move(options)), output) {}

private:
    static TcpSocketsOptions numbered(TcpSocketsOptions options) {
        options.next_number = [last = std::int64_t{0}]() mutable { return ++last; };
        return options;
    }
};

class Program final : public TcpSocketsOutput {
public:
    // Called for each arrival of a cycle. What it adds is what the cycle sends.
    using Does = std::function<void(TcpNews&, TcpCommands&)>;

    explicit Program(TcpSocketsOptions options = {}, Does does = {}) : does_(std::move(does)) {
        max_piece_ = options.max_piece;
        const auto on_place = std::move(options.on_place);
        options.on_place = [this, on_place](TcpPlace place) {
            if (on_place) on_place(place);
            const std::lock_guard lock(mutex_);
            ++places_[{place.kind, place.kind == TcpPlace::listening ? 0 : place.number}];
            if (place.kind == TcpPlace::listening) ports_.push_back(place.number);
            changed_.notify_all();
        };
        sockets_.emplace(std::move(options), *this);
        graph_ = std::thread([this] { run(); });
    }
    ~Program() {
        {
            const std::lock_guard lock(mutex_);
            closed_ = true;
            changed_.notify_all();
        }
        graph_.join();
        sockets_.reset();
    }

    // Set before the start.
    bool receives = true;           // it receives each stream from the first
    bool says_taken = true;         // of each stream that is over, as `tcp_service` may
    int lag = 0;                    // cycles by which what it sends comes later
    std::size_t max_pending = 0;  // zero: take every offer

    // As the connector does: a start, a stop and a send are never at the same time. A test
    // starts again only while the socket has nothing to give.
    void start() {
        const std::lock_guard call(calls_);
        {
            const std::lock_guard lock(mutex_);
            ++generation_;
            telling_ = 0;
            held_back_.clear();
        }
        sockets_->start();
    }
    void stop() {
        const std::lock_guard call(calls_);
        sockets_->stop();
    }

    // What the program sends in a cycle of its own.
    void ask(TcpCommands commands) { ask_all({std::move(commands)}); }
    // Cycles that follow each other, with no arrival between them.
    void ask_all(std::vector<TcpCommands> cycles) {
        const std::lock_guard lock(mutex_);
        for (auto& each : cycles) asked_.push_back(std::move(each));
        changed_.notify_all();
    }
    // Gives the attempt, a fresh one for each (STDSOCKET-29).
    std::int64_t listen(TcpAddress on = {"127.0.0.1", 0}) {
        TcpCommands said;
        said.attempt = ++attempt_;
        said.listen.push_back(std::move(on));
        ask(std::move(said));
        return attempt_;
    }
    void connect(TcpAddress to, std::shared_ptr<const void> key = {}) {
        TcpCommands said;
        said.connect.push_back({std::move(key), std::move(to)});
        ask(std::move(said));
    }
    void send(std::int64_t stream, std::string bytes, bool last = false) {
        TcpCommands said;
        said.send.push_back({stream, data_of(std::move(bytes)), last});
        ask(std::move(said));
    }
    void say(std::vector<std::int64_t> TcpCommands::*what, std::int64_t stream) {
        TcpCommands said;
        (said.*what).push_back(stream);
        ask(std::move(said));
    }

    // While held, no arrival is taken. Cycles that were asked for go on.
    void hold(bool held) {
        const std::lock_guard lock(mutex_);
        held_ = held;
        changed_.notify_all();
    }
    // While it keeps them, the tokens of arrivals are not let go: as in a cycle that lasts.
    void keep_tokens() {
        const std::lock_guard lock(mutex_);
        keeps_ = true;
    }
    void let_tokens_go() {
        const std::lock_guard lock(mutex_);
        keeps_ = false;
        for (auto& each : std::exchange(kept_, {})) let_go(each);
    }

    // ---- What a test waits for ----

    // Every other thing here is under the lock, and a test looks at none but in this.
    template <class Condition>
    void until(Condition condition) {
        std::unique_lock lock(mutex_);
        changed_.wait(lock, condition);
    }
    Told& of(std::int64_t stream) { return told_[stream]; }  // within `until` alone
    void wait_over(std::int64_t stream) {
        until([&] { return of(stream).over; });
    }
    void wait_failed(std::int64_t stream) {
        until([&] { return of(stream).failed; });
    }
    void wait_bytes(std::int64_t stream, std::size_t bytes) {
        until([&] { return of(stream).bytes >= bytes; });
    }
    void wait_pressed(std::int64_t stream) {
        until([&] { return of(stream).presses > 0; });
    }
    void wait_there(std::int64_t stream) {
        until([&] { return !of(stream).said.empty(); });
    }
    // `before`: how often it was there already.
    void wait_place(TcpPlace::Kind kind, std::int64_t number = 0, int before = 0) {
        until([&] { return places_[{kind, number}] > before; });
    }
    int times(TcpPlace::Kind kind, std::int64_t number = 0) {
        const std::lock_guard lock(mutex_);
        return places_[{kind, number}];
    }
    void wait_line(const std::string& part) {
        until([&] { return lines_with(part) > 0; });
    }
    std::int64_t port(std::size_t at = 0) {
        std::int64_t found = 0;
        until([&] {
            if (ports_.size() <= at) return false;
            found = ports_[at];
            return true;
        });
        return found;
    }
    // Until the socket has done all that it was asked before, has looked at the network since,
    // and the program has taken all that came of it, unless it is held.
    //
    // An empty cycle wakes the socket, and is over once it has waited since. Of three, the
    // first is sent behind all that was asked. So the wait of the second is behind that, and
    // the turn of the third begins behind it: it finds all of it, or there was no more.
    void settle() {
        for (int turn = 0; turn < 3; ++turn) {
            std::size_t mine = 0;
            {
                const std::lock_guard lock(mutex_);
                asked_.emplace_back();
                mine = done_ + asked_.size() + (asking_ ? 1 : 0);
                changed_.notify_all();
            }
            until([&] { return done_ >= mine && places_[{TcpPlace::waiting, 0}] > waits_before_; });
        }
        std::size_t given = 0;
        until([&] {
            given = offered_;
            return true;
        });
        until([&] { return held_ || taken_ >= given; });
    }

    Told told(std::int64_t stream) {
        const std::lock_guard lock(mutex_);
        return told_[stream];
    }
    Said said(std::int64_t stream) { return told(stream).said; }
    int lines(const std::string& part) {
        const std::lock_guard lock(mutex_);
        return lines_with(part);
    }
    int wrote_at_now() const { return wrote_at_.empty() ? -1 : wrote_at_.back(); }  // within `until`
    // Of all lines so far: how many have `part`, and `wrote_at_`.
    std::pair<int, std::vector<int>> lines_and_writes(const std::string& part) {
        const std::lock_guard lock(mutex_);
        return {lines_with(part), wrote_at_};
    }
    bool was_at(TcpPlace::Kind kind, std::int64_t number) {
        const std::lock_guard lock(mutex_);
        return places_[{kind, number}] > 0;
    }

    // ---- From the socket ----

    bool may_wait() const override { return max_pending != 0; }
    void give(TcpNews&& news) override {
        std::unique_lock lock(mutex_);
        if (!closed_) check(news);
        changed_.wait(lock, [this] { return closed_ || !max_pending || pending_.size() < max_pending; });
        if (closed_) {
            lock.unlock();
            news.token.reset();
            return;
        }
        // CSVC-20: it joins the last that waits, where that has nothing of the stream.
        if (pending_.empty() || pending_.back().count(news.stream) > 0) pending_.emplace_back();
        const auto stream = news.stream;
        pending_.back().emplace(stream, Arrival{std::move(news), generation_});
        ++offered_;
        changed_.notify_all();
    }
    void log(const std::string& line) override {
        const std::lock_guard lock(mutex_);
        lines_.push_back(line);
        wrote_at_.push_back(places_[{TcpPlace::wrote, 1}]);
        changed_.notify_all();
    }

private:
    struct Arrival {
        TcpNews news;
        int generation = 0;
    };
    // What the socket has given of one stream.
    struct Given {
        bool pressed = false;
        bool ended = false;
        bool failed = false;
        bool over = false;
    };

    // Under the lock, as all of these.
    void let_go(Arrival& arrival) {
        if (arrival.news.pressure == true && arrival.generation == generation_) --telling_;
        arrival.news.token.reset();
    }

    int lines_with(const std::string& part) const {
        return static_cast<int>(std::count_if(lines_.begin(), lines_.end(), [&](const auto& line) {
            return line.find(part) != std::string::npos;
        }));
    }

    // The rules on what is given, whatever the test (STDSOCKET-1, -2, -9, -12, -21, -29).
    void check(const TcpNews& news) {
        const bool first = given_.count(news.stream) == 0;
        CHECK(news.attempt.has_value() == (news.accepted || news.not_listening));
        Given& given = given_[news.stream];
        CHECK(!given.over);
        // Told of the start before: it has no first event here.
        const bool of_before = first && !news.opened && !news.accepted && !news.not_listening;
        if (of_before) {
            CHECK(news.failure.has_value());
            CHECK(news.stream <= last_);
        } else if (first) {
            CHECK(news.stream > last_);
            CHECK(news.not_listening.has_value() || news.pressure == false);
            CHECK(news.not_listening.has_value() == news.failure.has_value());
        } else {
            CHECK(!news.opened && !news.accepted && !news.not_listening);
        }
        last_ = std::max(last_, news.stream);
        if (news.piece) {
            CHECK(!given.ended && !given.failed && !news.failure);
            std::size_t size = 0;
            for (const auto& block : news.piece->blocks) {
                CHECK(block.size > 0 && block.size <= block.buffer->capacity());
                size += block.size;
            }
            CHECK(size <= max_piece_);
            CHECK(size > 0 || news.piece->last);
            CHECK((size > 0) == (news.token != nullptr));
            if (size > 0) {
                CHECK(telling_ == 0);
                CHECK(held_back_.count(news.stream) == 0);
            }
            given.ended = news.piece->last;
        }
        if (news.failure) {
            CHECK(!given.failed);
            given.failed = true;
            CHECK(!given.pressed || news.pressure == false);
        }
        if (news.pressure) {
            if (!first && !news.failure) CHECK(given.pressed != *news.pressure);
            CHECK(!*news.pressure || news.token != nullptr);
            given.pressed = *news.pressure;
            if (given.pressed) ++telling_;
        }
        if (news.over) {
            CHECK(!news.piece && !news.failure && !news.pressure && !given.pressed);
            given.over = true;
        }
    }

    // As text, for `told`.
    void write_down(const TcpNews& news) {
        Told& to = told_[news.stream];
        if (news.opened) {
            to.said.push_back("opened");
            to.address = news.opened->to;
            to.key = news.opened->key;
        }
        if (news.accepted) {
            to.said.push_back("accepted");
            to.address = news.accepted->peer;
            to.attempt = news.attempt;
            to.on = news.accepted->on;
        }
        if (news.not_listening) {
            to.said.push_back("not listening");
            to.attempt = news.attempt;
            to.address = *news.not_listening;
        }
        if (news.piece) {
            for (const auto& block : news.piece->blocks) {
                if (to.said.empty() || !to.said.back().starts_with("ok ")) to.said.push_back("ok ");
                to.bytes += block.size;
                const std::string_view bytes(block.buffer->data(), block.size);
                if (to.data.size() < MiB) to.data += bytes;
                if (to.said.back().size() < 100) to.said.back() += bytes.substr(0, 100);
            }
            if (news.piece->last) {
                to.said.push_back("end");
                to.ended = true;
            }
        }
        if (news.failure) {
            to.said.push_back("err " + news.failure->code);
            to.message = news.failure->message;
            to.failed = true;
        }
        if (news.pressure && !news.opened && !news.accepted) {
            // The word that comes with a failure is no word where there was no `true`.
            if (*news.pressure || to.pressed) to.said.push_back(*news.pressure ? "true" : "false");
            if (*news.pressure) ++to.presses;
            to.pressed = *news.pressure;
        }
        if (news.over) {
            to.said.push_back("over");
            to.over = true;
        }
    }

    void run() {
        for (;;) {
            std::optional<TcpCommands> asked;
            std::map<std::int64_t, Arrival> taken;
            {
                std::unique_lock lock(mutex_);
                changed_.wait(lock, [this] {
                    return closed_ || !asked_.empty() || (!held_ && !pending_.empty()) || !late_.empty();
                });
                if (closed_) break;
                waits_before_ = places_[{TcpPlace::waiting, 0}];
                if (!asked_.empty()) {
                    asked = std::move(asked_.front());
                    asked_.pop_front();
                    asking_ = true;
                } else if (!held_ && !pending_.empty()) {
                    taken = std::move(pending_.front());
                    pending_.pop_front();
                }
                changed_.notify_all();
                for (const auto& [stream, arrival] : taken) write_down(arrival.news);
            }
            const std::size_t arrivals = taken.size();
            cycle(std::move(asked), std::move(taken));
            const std::lock_guard lock(mutex_);
            if (std::exchange(asking_, false)) ++done_;
            taken_ += arrivals;
            changed_.notify_all();
        }
        const std::lock_guard lock(mutex_);
        pending_.clear();
        kept_.clear();
    }

    void cycle(std::optional<TcpCommands> asked, std::map<std::int64_t, Arrival> taken) {
        TcpCommands said = asked ? std::move(*asked) : TcpCommands{};
        bool told_true = false;
        for (auto& [stream, arrival] : taken) {
            TcpNews& news = arrival.news;
            told_true = told_true || news.pressure == true;
            if (receives && (news.opened || news.accepted)) said.receive.push_back(stream);
            if (says_taken && news.over) said.taken.push_back(stream);
            if (does_) does_(news, said);
        }
        if (lag > 0) {
            // One that has nothing of its own is there only for what is late.
            if (asked || !taken.empty()) late_.push_back(std::move(said));
            said = {};
            if (!late_.empty() && (static_cast<int>(late_.size()) > lag || taken.empty())) {
                said = std::move(late_.front());
                late_.pop_front();
            }
        } else {
            // What is paused in the cycle that says `true` gives nothing until it may
            // (STDSOCKET-23).
            const std::lock_guard lock(mutex_);
            for (const auto stream : said.resume) held_back_.erase(stream);
            if (told_true) held_back_.insert(said.pause.begin(), said.pause.end());
        }
        {
            const std::lock_guard call(calls_);
            sockets_->send(std::move(said));
        }
        // The cycle has ended.
        const std::lock_guard lock(mutex_);
        for (auto& [stream, arrival] : taken) {
            if (keeps_ && arrival.news.token) {
                kept_.push_back(std::move(arrival));
            } else {
                let_go(arrival);
            }
        }
    }

    const Does does_;
    std::size_t max_piece_ = 0;
    std::mutex calls_;
    std::optional<ScriptedSockets> sockets_;
    std::mutex mutex_;
    std::condition_variable changed_;
    bool closed_ = false;
    bool held_ = false;
    bool keeps_ = false;
    std::vector<Arrival> kept_;
    std::deque<TcpCommands> asked_;
    std::int64_t attempt_ = 36;    // of the last `listen`, on the test's thread alone
    std::deque<std::map<std::int64_t, Arrival>> pending_;
    std::deque<TcpCommands> late_;
    // Of `settle`.
    bool asking_ = false;          // a cycle that was asked for is under way
    std::size_t done_ = 0;         // cycles that were asked for, and have ended
    int waits_before_ = 0;         // how often the socket had waited when the last cycle began
    std::size_t offered_ = 0;      // arrivals, and those whose cycles have ended
    std::size_t taken_ = 0;
    std::map<std::int64_t, Told> told_;
    std::map<std::pair<TcpPlace::Kind, std::int64_t>, int> places_;
    std::vector<std::int64_t> ports_;
    Said lines_;
    std::vector<int> wrote_at_;    // how often the first stream had been written, at each line
    // Of `check`.
    int generation_ = 0;
    int telling_ = 0;
    std::int64_t last_ = 0;
    std::map<std::int64_t, Given> given_;
    std::set<std::int64_t> held_back_;
    std::thread graph_;
};

// ---- What programs do ----

// The bytes of a piece, to be sent on, `times` over.
TcpSend sent_on(TcpNews& news, std::int64_t to, int times = 1) {
    TcpSend send;
    send.stream = to;
    if (news.piece) {
        auto held = std::make_shared<TcpPiece>(std::move(*news.piece));
        Bytes data;
        for (int time = 0; time < times; ++time) {
            for (const auto& block : held->blocks) data.blocks.emplace_back(block.buffer->data(), block.size);
        }
        send.last = held->last;
        data.owner = std::move(held);
        send.data = TcpData::share(data);
    }
    // One that breaks ends what it is passed on to.
    if (news.failure) send.last = true;
    return send;
}

// Passes `from` on to `to`, and pauses the one while the other is behind.
void pass_on(std::int64_t from, std::int64_t to, TcpNews& news, TcpCommands& said, bool heeds = true,
             int times = 1) {
    if (heeds && news.stream == to && news.pressure && !news.opened && !news.accepted) {
        (*news.pressure ? said.pause : said.resume).push_back(from);
    }
    if (news.stream == from && (news.piece || news.failure)) said.send.push_back(sent_on(news, to, times));
}

void echo(TcpNews& news, TcpCommands& said) { pass_on(news.stream, news.stream, news, said); }

// Marks as small as these are soon reached, and what the system holds is above them.
TcpSocketsOptions small() {
    TcpSocketsOptions options;
    options.max_queued_bytes = 256 * KiB;
    options.pressure_high_mark = 256 * KiB;
    options.pressure_low_mark = 128 * KiB;
    options.max_unsent = 512 * KiB;
    options.max_piece = 16 * KiB;
    return options;
}

// Connections to a program that listens, in the order of their numbers, from 1.
std::vector<std::unique_ptr<Far>> come_in(Program& program, int count) {
    std::vector<std::unique_ptr<Far>> fars;
    for (int at = 0; at < count; ++at) fars.push_back(far_to(program.port()));
    program.wait_there(count);
    return fars;
}

// Bytes for a stream that takes none now, and that has none waiting: until they are there.
void send_and_leave(Program& program, Far& far, std::int64_t stream, std::string_view bytes) {
    const int before = program.times(TcpPlace::kept, stream);
    CHECK(far.send(bytes));
    program.wait_place(TcpPlace::kept, stream, before);
}

// Until an end or a reset that another connection has sent is there, where the socket says
// nothing of it: the loopback interface keeps the order, so what `far` sends now comes later.
void wait_for_the_network(Program& program, Far& far, std::int64_t stream) {
    const std::size_t before = program.told(stream).bytes;
    CHECK(far.send("."));
    program.wait_bytes(stream, before + 1);
    program.settle();
}

// ---- One stream ----

void a_stream_that_the_program_opens() {
    Peer peer;
    peer.listen();
    Program program;
    program.start();
    const auto key = std::make_shared<const int>(7);
    program.connect(peer.address(), key);
    const auto far = peer.accept();
    program.send(1, "question");
    CHECK(far->read(8) == "question");
    CHECK(far->send("answer"));
    program.wait_bytes(1, 6);
    CHECK(far->send(", more"));
    far->end();
    program.until([&] { return program.of(1).ended; });
    // It can still send (STDSOCKET-9).
    program.send(1, "thanks", true);
    CHECK(far->read_to_end() == "thanks");
    CHECK(!far->broken());
    program.wait_over(1);
    const Told told = program.told(1);
    CHECK((told.said == Said{"opened", "ok answer, more", "end", "over"}));
    CHECK(told.key == key);
    CHECK(told.address == peer.address());
    program.wait_place(TcpPlace::released, 1);
}

void a_stream_that_comes_in() {
    Program program;
    program.start();
    program.listen();
    auto far = far_to(program.port());
    program.wait_there(1);
    program.send(1, "hello", true);
    CHECK(far->read_to_end() == "hello");
    CHECK(far->send("bye"));
    far->end();
    program.wait_over(1);
    const Told told = program.told(1);
    CHECK((told.said == Said{"accepted", "ok bye", "end", "over"}));
    CHECK(told.address.host == "127.0.0.1" && told.address.port > 0);
    CHECK(told.attempt == 37);
    CHECK((told.on == TcpAddress{"127.0.0.1", 0}));
}

// Bytes sent before there is a connection wait for it (STDSOCKET-5), also in the cycle that
// is told of the stream, and the end behind them.
void bytes_sent_before_the_connection() {
    Peer peer;
    peer.listen();
    Program program({}, [](TcpNews& news, TcpCommands& said) {
        if (!news.opened) return;
        said.send.push_back({news.stream, data_of("a"), false});
        said.send.push_back({news.stream, data_of("b"), false});
    });
    program.start();
    program.connect(peer.address());
    program.wait_there(1);
    program.send(1, "c", true);
    const auto far = peer.accept();
    CHECK(far->read_to_end() == "abc");
}

void every_byte_both_ways() {
    Program program({}, echo);
    program.start();
    program.listen();
    auto fars = come_in(program, 1);
    fars[0]->reads();
    fars[0]->sends(3 * MiB + 17);
    CHECK(fars[0]->has_all(3 * MiB + 17));
    program.wait_over(1);
    CHECK(!program.told(1).failed);
}

// Empty bytes are nothing, and a second end neither (STDSOCKET-3, STDSOCKET-10).
void empty_bytes_and_two_ends() {
    Program program;
    program.start();
    program.listen();
    auto far = far_to(program.port());
    program.wait_there(1);
    program.send(1, "");
    TcpCommands said;
    said.send.push_back({1, data_of(std::vector<std::string>{"", "a", "", "b", ""}), false});
    said.send.push_back({1, {}, false});
    program.ask(std::move(said));
    program.send(1, "", true);
    program.send(1, "", true);
    program.send(1, "", false);
    CHECK(far->read_to_end() == "ab");
    far->end();
    program.wait_over(1);
    CHECK((program.said(1) == Said{"accepted", "end", "over"}));
}

void bytes_after_the_end() {
    Program program;
    program.start();
    program.listen();
    auto far = far_to(program.port());
    program.wait_there(1);
    program.send(1, "a", true);
    CHECK(far->read_to_end() == "a");
    program.send(1, "b");
    program.wait_over(1);
    CHECK((program.said(1) == Said{"accepted", "err std.socket.write", "over"}));
    // Later sends are dropped, and so is all that names it.
    program.send(1, "c");
    program.say(&TcpCommands::close, 1);
    program.say(&TcpCommands::finish, 1);
    program.say(&TcpCommands::pause, 1);
    program.settle();
    CHECK(program.said(1).size() == 3);
}

// Each value is written whole, and in order (STDSOCKET-4), however many blocks it is of.
void many_blocks_and_two_callers() {
    TcpSocketsOptions options;
    options.write_blocks = 7;
    Program program(options);
    program.start();
    program.listen();
    auto far = far_to(program.port());
    program.wait_there(1);
    std::string expected;
    TcpCommands said;
    for (int caller = 0; caller < 2; ++caller) {
        std::vector<std::string> blocks;
        for (int block = 0; block < 2'000; ++block) {
            blocks.push_back(std::string(static_cast<std::size_t>(block % 300), static_cast<char>('a' + caller)));
            expected += blocks.back();
        }
        said.send.push_back({1, data_of(std::move(blocks)), caller == 1});
    }
    program.ask(std::move(said));
    CHECK(far->read_to_end() == expected);
}

// Nothing is read before the program receives it (STDSOCKET-19), and its bytes are there.
void nothing_comes_before_it_is_received() {
    Program program;
    program.receives = false;
    program.start();
    program.listen();
    auto far = far_to(program.port());
    CHECK(far->send("first"));
    program.wait_there(1);
    program.settle();
    CHECK((program.said(1) == Said{"accepted"}));
    program.say(&TcpCommands::receive, 1);
    program.wait_bytes(1, 5);
    // Nor once it receives no longer.
    program.say(&TcpCommands::leave, 1);
    program.settle();
    CHECK(far->send("second"));
    far->end();
    program.settle();
    CHECK((program.said(1) == Said{"accepted", "ok first"}));
    program.say(&TcpCommands::receive, 1);
    program.until([&] { return program.of(1).ended; });
    CHECK((program.said(1) == Said{"accepted", "ok firstsecond", "end"}));
}

// ---- Connections that are not made ----

// The failure of a connection to `to`, and that nothing else is said of it.
std::string failure_of(TcpSocketsOptions options, TcpAddress to) {
    Program program(std::move(options));
    program.start();
    program.connect(std::move(to));
    program.wait_over(1);
    CHECK((program.said(1) == Said{"opened", "err std.socket.connect", "over"}));
    return program.told(1).message;
}

bool has(const std::string& text, const std::string& part) { return text.find(part) != std::string::npos; }

void a_closed_port() {
    Peer peer;  // it does not listen
    CHECK(has(failure_of({}, peer.address()), "cannot connect to 127.0.0.1 port "));
}

// By default no connection can complete. The read end of a pipe never becomes
// writable, and keeping the other end open keeps it from reporting a hangup.
struct Script {
    TcpSocketsOptions options;
    std::atomic<std::int64_t> micros{0};
    int ends[2];

    Script() {
        need(::pipe(ends) == 0, "tcp_sockets: pipe");
        options.manual_time = [this] {
            return std::chrono::steady_clock::time_point{} + std::chrono::microseconds(micros.load());
        };
        options.pending_socket = [this] {
            const int fd = ::dup(ends[0]);
            need(fd >= 0, "tcp_sockets: dup");
            return fd;
        };
        options.search = [](const std::string& host) { return TcpFound{{}, host + " is nowhere"}; };
    }
    ~Script() {
        ::close(ends[0]);
        ::close(ends[1]);
    }

    void advance(Program& program, std::chrono::microseconds by) {
        micros += by.count();
        program.settle();  // empty cycles wake the socket and take what it gave
    }
};

void connections_that_are_refused() {
    Script script;
    auto& options = script.options;
    for (const std::int64_t port : {std::int64_t{0}, std::int64_t{-1}, std::int64_t{65'536},
                                    std::numeric_limits<std::int64_t>::max()}) {
        CHECK(has(failure_of(options, {"127.0.0.1", port}), "a port is from 1 to 65535"));
    }
    CHECK(has(failure_of(options, {"", 80}), "no host has this name"));
    CHECK(has(failure_of(options, {"127.0.0.1\0x"s, 80}), "no host has this name"));

    const TcpAddress to{"127.0.0.1", 80};
    options.connect_timeout = 0s;
    CHECK(has(failure_of(options, to), "connect_timeout"));
    options.connect_timeout = -1s;
    CHECK(has(failure_of(options, to), "connect_timeout"));
    options.connect_timeout = 1s;
    options.keep_alive = 0s;
    CHECK(has(failure_of(options, to), "keep_alive"));
    options.keep_alive.reset();
    CHECK(has(failure_of(options, {"a.name", 80}), "a.name is nowhere"));
    options.search = [](const std::string&) { return TcpFound{}; };
    CHECK(has(failure_of(options, {"a.name", 80}), "the host has no address"));
    options.search = [](const std::string&) -> TcpFound { throw std::runtime_error("it broke"); };
    CHECK(has(failure_of(options, {"a.name", 80}), "it broke"));
}

struct HeldSearch : Script {
    const std::shared_ptr<Signal> begun = std::make_shared<Signal>();
    const std::shared_ptr<Signal> go = std::make_shared<Signal>();

    HeldSearch(std::chrono::microseconds timeout, std::vector<std::string> addresses) {
        options.connect_timeout = timeout;
        // The resolver can outlive the program and the fixture.
        options.search = [begun = begun, go = go, addresses = std::move(addresses)](const std::string&) {
            begun->say();
            go->wait();
            return TcpFound{addresses, {}};
        };
    }

    void start(Program& program) {
        program.start();
        program.connect({"slow", 80});
        begun->wait();
    }
};

// STDSOCKET-7. The search is still running when the deadline passes.
void a_search_deadline() {
    HeldSearch script(1ms, {"127.0.0.1"});
    Program program(script.options);
    script.start(program);
    script.advance(program, 999us);
    CHECK((program.said(1) == Said{"opened"}));
    script.advance(program, 1us);
    CHECK((program.said(1) == Said{"opened", "err std.socket.connect", "over"}));
    CHECK(has(program.told(1).message, "its address was not found in time"));
    script.go->say();
}

// STDSOCKET-7. Two addresses split only what is left after the search.
void unanswered_addresses() {
    HeldSearch script(50ms, {"127.0.0.1", "127.0.0.2"});
    Program program(script.options);
    script.start(program);
    script.advance(program, 10ms);
    script.go->say();
    program.wait_place(TcpPlace::asked, 1);
    script.advance(program, 20ms - 1us);
    CHECK(program.times(TcpPlace::asked, 1) == 1);
    script.advance(program, 1us);
    CHECK(program.times(TcpPlace::asked, 1) == 2);
    script.advance(program, 20ms - 1us);
    CHECK((program.said(1) == Said{"opened"}));
    script.advance(program, 1us);
    CHECK((program.said(1) == Said{"opened", "err std.socket.connect", "over"}));
    CHECK(has(program.told(1).message, "127.0.0.2 did not answer in time"));
}

// The longest times do no harm, and no keep-alive neither.
void options_at_their_ends() {
    for (const bool longest : {true, false}) {
        Peer peer;
        peer.listen();
        TcpSocketsOptions options;
        if (longest) {
            options.connect_timeout = std::chrono::microseconds::max();
            options.keep_alive = std::chrono::microseconds::max();
        } else {
            options.keep_alive = std::nullopt;
        }
        Program program(options);
        program.start();
        program.connect(peer.address());
        CHECK(peer.accept()->send("a"));
        program.wait_bytes(1, 1);
    }
}

// The search has no end of its own, so it is not waited for: not by the time to connect,
// and not by the socket's end. A search that is slow holds no other one up.
void a_search_that_takes_too_long() {
    Peer peer;
    peer.listen();
    const auto go = std::make_shared<Signal>();
    TcpSocketsOptions options;
    options.connect_timeout = 300ms;
    options.search = [go](const std::string& host) {
        if (host == "slow") go->wait();
        return TcpFound{{"127.0.0.1"}, {}};
    };
    {
        Program program(options);
        program.start();
        program.connect({"slow", peer.port()});
        program.wait_there(1);
        program.connect({"quick", peer.port()});
        const auto far = peer.accept();
        CHECK(far->send("a"));
        program.wait_bytes(2, 1);
        // No more commands. The socket's own poll deadline must wake it.
        program.wait_over(1);
        CHECK((program.said(1) == Said{"opened", "err std.socket.connect", "over"}));
        CHECK(has(program.told(1).message, "its address was not found in time"));
        program.connect({"slow", peer.port()});
        program.wait_there(3);
    }
    go->say();
}

// With as many searches as may run, the others wait for one of them.
void more_searches_than_threads() {
    Peer peer;
    peer.listen();
    std::atomic<int> running{0};
    std::atomic<int> most{0};
    TcpSocketsOptions options;
    options.max_searches = 2;
    options.search = [&](const std::string&) {
        const int now = ++running;
        for (int seen = most; now > seen && !most.compare_exchange_weak(seen, now);) {
        }
        --running;
        return TcpFound{{"127.0.0.1"}, {}};
    };
    Program program(options);
    program.start();
    TcpCommands said;
    for (int at = 0; at < 20; ++at) said.connect.push_back({{}, {"a.name", peer.port()}});
    program.ask(std::move(said));
    std::vector<std::unique_ptr<Far>> fars;
    for (int at = 0; at < 20; ++at) fars.push_back(peer.accept());
    CHECK(most >= 1 && most <= 2);
}

// One that waits for a thread is not begun once nobody waits for it: its stream has gone or
// its address is listened at no longer, or its start is over. A new start has no more
// threads than the one before.
void searches_that_nobody_waits_for() {
    for (const bool starts_again : {false, true}) {
        Peer peer;
        peer.listen();
        const auto go = std::make_shared<Signal>();
        const auto begun = std::make_shared<Signal>();
        std::mutex mutex;
        Said hosts;
        TcpSocketsOptions options;
        options.max_searches = 1;
        options.search = [&, go, begun](const std::string& host) {
            {
                const std::lock_guard lock(mutex);
                hosts.push_back(host);
            }
            begun->say();
            if (host == "slow") go->wait();
            return TcpFound{{"127.0.0.1"}, {}};
        };
        Program program(options);
        program.start();
        program.connect({"slow", peer.port()});
        begun->wait();
        program.connect({"nobody's", peer.port()});
        program.listen({"nobody's either", 0});
        program.settle();
        if (starts_again) {
            program.stop();
            program.start();
            program.wait_over(1);
        } else {
            program.say(&TcpCommands::close, 2);
            TcpCommands said;
            said.unlisten.push_back({"nobody's either", 0});
            program.ask(std::move(said));
        }
        program.wait_over(2);
        program.connect({"last", peer.port()});
        program.settle();
        {
            const std::lock_guard lock(mutex);
            CHECK((hosts == Said{"slow"}));
        }
        go->say();
        std::vector<std::unique_ptr<Far>> fars;
        for (int each = starts_again ? 1 : 0; each < 2; ++each) {
            fars.push_back(peer.accept());
            CHECK(fars.back()->send("a"));
        }
        program.wait_bytes(starts_again ? 4 : 3, 1);
        const std::lock_guard lock(mutex);
        CHECK((hosts == Said{"slow", "last"}));
    }
}

// Says when a thread that has called `on_this_thread` ends.
struct Leaves {
    std::shared_ptr<Signal> gone;
    ~Leaves() {
        if (gone) gone->say();
    }
    static void on_this_thread(std::shared_ptr<Signal> gone) {
        thread_local Leaves leaves;
        leaves.gone = std::move(gone);
    }
};

// An address that never answers leaves time for the one behind it (STDSOCKET-7).
void an_address_that_never_answers() {
    Peer silent;
    if (!silent.never_answers()) return;
    TcpSocketsOptions options;
    options.connect_timeout = 300ms;
    CHECK(has(failure_of(options, silent.address()), "did not answer in time"));

    // The one behind it has the same port, at the other family's address.
    const int socket = ::socket(AF_INET6, SOCK_STREAM, 0);
    if (socket < 0) return;  // no IPv6 here
    const int on = 1;
    ::setsockopt(socket, IPPROTO_IPV6, IPV6_V6ONLY, &on, sizeof on);
    Name name(AF_INET6, silent.port());
    if (::bind(socket, name.get(), name.length) == 0 && ::listen(socket, 8) == 0) {
        options.connect_timeout = 2s;
        options.search = [&](const std::string&) { return TcpFound{{silent.host(), "::1"}, {}}; };
        Program program(options);
        program.start();
        program.connect({"a.name", silent.port()});
        Far far(::accept(socket, nullptr, nullptr));
        CHECK(far.send("a"));
        program.wait_bytes(1, 1);
        CHECK((program.said(1) == Said{"opened", "ok a"}));
    }
    ::close(socket);
}

// A refusal has the next address tried at once, and what is no address is left out.
void an_address_that_refuses() {
    Peer peer;
    peer.listen();
    TcpSocketsOptions options;
    options.search = [](const std::string&) { return TcpFound{{"nothing", "::1", "127.0.0.1"}, {}}; };
    Program program(options);
    program.start();
    program.connect({"a.name", peer.port()});
    const auto far = peer.accept();
    CHECK(far->send("a"));
    program.wait_bytes(1, 1);
    CHECK((program.said(1) == Said{"opened", "ok a"}));
}

// A connection made in time is taken, also where the socket looks after the time. The hook
// lets the time to connect pass, once the other side has the connection.
void the_time_runs_out_before_the_socket_looks() {
    Peer peer;
    peer.listen();
    Script script;
    auto& options = script.options;
    options.pending_socket = {};
    options.connect_timeout = 500ms;
    std::unique_ptr<Far> far;
    options.on_place = [&](TcpPlace place) {
        if (place.kind != TcpPlace::asked) return;
        far = peer.accept();
        far->send("greeting");
        script.micros += (options.connect_timeout + 1us).count();
    };
    Program program(options);
    program.start();
    program.connect(peer.address());
    program.wait_bytes(1, 8);
    CHECK((program.said(1) == Said{"opened", "ok greeting"}));
}

// One that is made and broken before the socket looks was made all the same: no other
// address is tried, and the bytes that arrived are given.
void a_connection_that_breaks_before_the_socket_looks() {
#ifdef __linux__
    // Other systems drop the bytes that a reset finds unread.
    Peer peer;
    peer.listen();
    TcpSocketsOptions options;
    options.on_place = [&](TcpPlace place) {
        if (place.kind != TcpPlace::asked) return;
        const auto far = peer.accept();
        far->send("ab");
        far->reset();
    };
    Program program(options);
    program.start();
    program.connect(peer.address());
    program.wait_over(1);
    CHECK((program.said(1) == Said{"opened", "ok ab", "err std.socket.read", "over"}));
#endif
}

// ---- Listening ----

void addresses_that_cannot_be_listened_at() {
    Peer taken;
    taken.listen();
    Program program;
    program.start();
    program.listen();
    auto far = far_to(program.port());
    program.wait_there(1);
    std::int64_t number = 1;
    for (const TcpAddress& on : {taken.address(), TcpAddress{"127.0.0.1", -1}, TcpAddress{"127.0.0.1", 65'536},
                                 TcpAddress{"", 80}, TcpAddress{"192.0.2.1", 0}}) {
        const auto attempt = program.listen(on);
        program.wait_over(++number);
        CHECK((program.said(number) == Said{"not listening", "err std.socket.listen", "over"}));
        CHECK(program.told(number).address == on);
        CHECK(program.told(number).attempt == attempt);
        CHECK(has(program.told(number).message, "cannot listen at " + on.host + " port "));
    }
    // No other listener and no stream is harmed.
    CHECK(far->send("a"));
    program.wait_bytes(1, 1);
    far_to(program.port());
    program.wait_there(++number);
    CHECK(program.said(number).front() == "accepted");
}

// It may be tried again, once the port is free (STDSOCKET-18).
void a_port_that_becomes_free() {
    auto taken = std::make_unique<Peer>();
    taken->listen();
    const TcpAddress on = taken->address();
    Program program;
    program.start();
    const auto first = program.listen(on);
    program.wait_over(1);
    CHECK(program.told(1).attempt == first);
    taken.reset();
    const auto second = program.listen(on);
    CHECK(program.port() == on.port);
    far_to(on.port);
    program.wait_there(2);
    CHECK(program.told(2).on == on);
    CHECK(program.told(2).attempt == second);
}

#ifdef __linux__
void a_batch_of_listeners() {
    Program program;
    program.start();
    TcpCommands start, stop;
    start.attempt = 1;
    for (int i = 1; i <= 100; ++i) {
        const TcpAddress on{"127.0.0." + std::to_string(i), 0};
        start.listen.push_back(on);
        start.listen.push_back(on);
        stop.unlisten.push_back(on);
    }
    program.ask(start);
    program.settle();
    CHECK(program.times(TcpPlace::listening) == 100);
    program.ask(stop);
    start.attempt = 2;
    program.ask(start);
    program.settle();
    CHECK(program.times(TcpPlace::listening) == 200);
    // The first and the last of the new ones are of the new batch.
    std::int64_t number = 0;
    for (const int at : {1, 100}) {
        Name to(AF_INET, static_cast<int>(program.port(static_cast<std::size_t>(99 + at))));
        reinterpret_cast<sockaddr_in&>(to.address).sin_addr.s_addr =
            htonl(INADDR_LOOPBACK - 1 + static_cast<in_addr_t>(at));
        const Far far(new_socket());
        need(::connect(far.descriptor(), to.get(), to.length) == 0, "tcp_sockets: connect");
        program.wait_there(++number);
        CHECK((program.told(number).on == TcpAddress{"127.0.0." + std::to_string(at), 0}));
        CHECK(program.told(number).attempt == 2);
    }
}
#endif

void an_address_that_is_listened_at_no_longer() {
    Program program;
    program.start();
    const auto first = program.listen();
    program.listen();  // it does already
    const auto port = program.port();
    auto far = far_to(port);
    program.wait_there(1);
    CHECK(program.told(1).attempt == first);
    TcpCommands said;
    said.unlisten.push_back({"127.0.0.1", 0});
    program.ask(std::move(said));
    program.settle();
    CHECK(!listens(static_cast<int>(port)));
    // Its streams stay.
    CHECK(far->send("a"));
    program.wait_bytes(1, 1);
    const auto again = program.listen();
    const auto second = far_to(program.port(1));
    program.wait_there(2);
    CHECK((program.said(2) == Said{"accepted"}));
    CHECK(program.told(2).attempt == again);
}

// Whether a program may ask to listen at 192.0.2.1, which no system has.
bool may_ask_for_what_nobody_has() {
#ifdef __APPLE__
    Name name(AF_INET, 0);
    reinterpret_cast<sockaddr_in&>(name.address).sin_addr.s_addr = htonl(0xC0000201);
    const int socket = new_socket();
    const int error = ::bind(socket, name.get(), name.length) == 0 ? 0 : errno;
    const bool left_out = is_left_out(error, "a listener at 192.0.2.1");
    ::close(socket);
    return !left_out;
#else
    return true;
#endif
}

// A name is listened at with all of its addresses that this system has, and at one that it
// has twice once.
void a_name_that_is_listened_at() {
    std::vector<std::string> addresses{"127.0.0.1", "::1", "127.0.0.1", "::1"};
    if (may_ask_for_what_nobody_has()) addresses.insert(addresses.begin(), "192.0.2.1");
    TcpSocketsOptions options;
    options.search = [addresses](const std::string&) { return TcpFound{addresses, {}}; };
    Program program(options);
    program.start();
    // The system gives each listener a port of its own, so one too many shows.
    program.listen({"a.name", 0});
    std::vector<std::unique_ptr<Far>> fars;
    fars.push_back(far_to(program.port()));
    const int six = ::socket(AF_INET6, SOCK_STREAM, 0);
    const bool has_six = six >= 0 && ::bind(six, Name(AF_INET6, 0).get(), Name(AF_INET6, 0).length) == 0;
    if (six >= 0) ::close(six);
    if (has_six) fars.push_back(far_to(program.port(1), AF_INET6));
    program.wait_there(static_cast<std::int64_t>(fars.size()));
    CHECK((program.told(1).on == TcpAddress{"a.name", 0}));
    program.settle();
    CHECK(program.times(TcpPlace::listening) == static_cast<int>(fars.size()));
    options.search = [](const std::string&) { return TcpFound{{}, "nowhere"}; };
    Program other(options);
    other.start();
    other.listen({"a.name", 0});
    other.wait_over(1);
    CHECK(has(other.told(1).message, "nowhere"));
}

// Where this system has an address of a name and does not give it, the program is told, and
// the name is listened at with none of the others (STDSOCKET-18).
void a_name_with_an_address_that_is_refused() {
    Peer taken;
    taken.listen();
    TcpSocketsOptions options;
    options.search = [](const std::string&) { return TcpFound{{"::1", "127.0.0.1"}, {}}; };
    Program program(options);
    program.start();
    program.listen({"a.name", taken.port()});
    program.wait_over(1);
    CHECK((program.said(1) == Said{"not listening", "err std.socket.listen", "over"}));
    CHECK(has(program.told(1).message, "127.0.0.1: "));
    program.settle();
    CHECK(program.times(TcpPlace::listening) == 0);
}

// One that goes while its name is looked for is not opened after all.
void a_listener_that_goes_during_the_search() {
    const auto go = std::make_shared<Signal>();
    const auto begun = std::make_shared<Signal>();
    TcpSocketsOptions options;
    options.max_searches = 1;
    options.search = [go, begun](const std::string&) {
        begun->say();
        go->wait();
        return TcpFound{{"127.0.0.1"}, {}};
    };
    Program program(options);
    program.start();
    program.listen({"a.name", 0});
    begun->wait();
    TcpCommands said;
    said.unlisten.push_back({"a.name", 0});
    program.ask(std::move(said));
    // Its search has the only thread, so the answer to this one comes behind its own.
    program.listen({"another.name", 0});
    program.settle();
    go->say();
    program.port();
    program.settle();
    CHECK(program.times(TcpPlace::listening) == 1);
    CHECK(program.said(1).empty());
}

// Each that is refused is told of before the next is taken, however many there are: they have
// no other limit. The hook has them all wait before the socket looks.
void many_that_are_refused() {
    constexpr int count = 20;
    TcpSocketsOptions options;
    options.keep_alive = 0s;
    std::vector<std::unique_ptr<Far>> fars;
    int untold = 0;
    int most = 0;
    options.on_place = [&](TcpPlace place) {
        if (place.kind == TcpPlace::listening) {
            for (int at = 0; at < count; ++at) fars.push_back(far_to(place.number));
        }
        // Its turn has told of all that it had.
        if (place.kind == TcpPlace::waiting) untold = 0;
        if (place.kind == TcpPlace::released) most = std::max(most, ++untold);
    };
    Program program(options);
    program.start();
    program.listen();
    program.wait_over(count);
    CHECK((program.said(count) == Said{"accepted", "err std.socket.connect", "over"}));
    program.settle();
    CHECK(most == 1);
}

// Above `max_connections` one that comes in waits, and one that is opened fails
// (STDSOCKET-28).
void as_many_connections_as_may_be() {
    Peer peer;
    peer.listen();
    TcpSocketsOptions options;
    options.max_connections = 2;
    Program program(options);
    program.start();
    program.connect(peer.address());
    const auto out = peer.accept();
    program.listen();
    auto fars = std::vector<std::unique_ptr<Far>>();
    fars.push_back(far_to(program.port()));
    program.wait_there(2);
    fars.push_back(far_to(program.port()));
    CHECK(fars[1]->send("waits"));
    program.settle();
    CHECK(program.said(3).empty());
    program.connect(peer.address());
    program.wait_over(3);
    CHECK((program.said(3) == Said{"opened", "err std.socket.connect", "over"}));
    CHECK(has(program.told(3).message, "2 connections are open"));
    program.say(&TcpCommands::close, 2);
    program.wait_bytes(4, 5);
    CHECK((program.said(4) == Said{"accepted", "ok waits"}));
    // The end of one makes room too, once it is closed.
    out->end();
    program.send(1, "", true);
    program.wait_place(TcpPlace::released, 1);
    program.connect(peer.address());
    const auto again = peer.accept();
    CHECK(again->send("a"));
    program.wait_bytes(5, 1);
}

// With room for one, one of two that wait comes in.
void room_for_one_of_two() {
    TcpSocketsOptions options;
    options.max_connections = 1;
    Program program(options);
    program.start();
    program.listen();
    std::vector<std::unique_ptr<Far>> fars;
    for (int each = 0; each < 3; ++each) fars.push_back(far_to(program.port()));
    for (const std::int64_t stream : {1, 2, 3}) {
        program.wait_there(stream);
        program.settle();
        CHECK(program.said(stream + 1).empty());
        program.say(&TcpCommands::close, stream);
    }
}

// With no keep-alive that fits, one that comes in fails as one that is opened does
// (STDSOCKET-16).
void no_keep_alive_for_one_that_comes_in() {
    TcpSocketsOptions options;
    options.keep_alive = 0s;
    Program program(options);
    program.start();
    program.listen();
    const auto far = far_to(program.port());
    program.wait_over(1);
    CHECK((program.said(1) == Said{"accepted", "err std.socket.connect", "over"}));
    CHECK(far->read_to_end().empty());
}

// ---- Relays ----

enum class Reads {
    at_once,
    behind,   // once it has sent all
    pressed,  // once the program was told that it is behind
    never,
};

struct Relay {
    TcpSocketsOptions options{};
    bool heeds = true;
    std::size_t there = 0;
    std::size_t back = 0;
    Reads near = Reads::at_once;
    Reads far = Reads::at_once;
    int times = 1;
    int lag = 0;
    enum { whole, waits, fails } comes = whole;
};

// Stream 1 is passed on to stream 2 and back, beside ten that are sent back what they send
// and are whole in every case.
void relay(Relay what) {
    constexpr int all = 12;
    constexpr std::size_t beside = 2 * MiB;
    Signal pressed[2];
    Program program(what.options, [&](TcpNews& news, TcpCommands& said) {
        if (news.stream > 2) return echo(news, said);
        if (news.pressure == true) pressed[news.stream - 1].say();
        pass_on(1, 2, news, said, what.heeds, what.times);
        pass_on(2, 1, news, said, what.heeds, what.times);
    });
    program.lag = what.lag;
    program.start();
    program.listen();
    auto fars = come_in(program, all);
    std::thread late[2];
    const auto plays = [&](std::size_t at, Reads reads, std::size_t size) {
        Far& far = *fars[at];
        far.let_read(reads == Reads::at_once);
        far.sends(size, [&far, reads] {
            if (reads == Reads::behind) far.let_read(true);
        });
        if (reads == Reads::never) return;
        far.reads(what.times == 1);
        if (reads == Reads::pressed) {
            late[at] = std::thread([&, at] {
                pressed[at].wait();
                fars[at]->let_read(true);
            });
        }
    };
    for (std::size_t at = 2; at < all; ++at) plays(at, Reads::at_once, beside);
    plays(0, what.near, what.there);
    plays(1, what.far, what.back);

    const auto times = static_cast<std::size_t>(what.times);
    if (what.comes == Relay::whole) {
        CHECK(fars[0]->has_all(what.back * times));
        CHECK(fars[1]->has_all(what.there * times));
        for (int stream = 1; stream <= 2; ++stream) {
            program.wait_over(stream);
            CHECK(!program.told(stream).failed);
        }
    } else if (what.comes == Relay::fails) {
        program.wait_failed(2);
        program.until([&] {
            const Said& said = program.of(2).said;
            return std::find(said.begin(), said.end(), "err std.socket.unsent_limit") != said.end();
        });
    } else {
        // Nothing moves, and the log names who takes nothing.
        program.wait_line(program.told(2).address.host + " port " + std::to_string(program.told(2).address.port) +
                          " has taken nothing");
        CHECK(!program.told(2).failed && !program.told(1).failed);
    }
    for (std::size_t at = 2; at < all; ++at) {
        CHECK(fars[at]->has_all(beside));
        program.wait_over(static_cast<std::int64_t>(at) + 1);
        CHECK(!program.told(static_cast<std::int64_t>(at) + 1).failed);
    }
    for (auto& each : late) {
        if (each.joinable()) each.join();
    }
}

void a_relay_whose_far_side_reads_late() {
    relay({.there = 48 * MiB, .near = Reads::at_once, .far = Reads::pressed});
    relay({.options = small(), .there = 16 * MiB, .far = Reads::pressed});
}
void a_relay_whose_sides_both_read_late() {
    relay({.there = 32 * MiB, .back = 32 * MiB, .near = Reads::pressed, .far = Reads::pressed});
    relay({.options = small(), .there = 16 * MiB, .back = 16 * MiB, .near = Reads::pressed, .far = Reads::pressed});
}
void a_relay_both_ways_and_one_side_sends_first() {
    relay({.there = 32 * MiB, .back = 32 * MiB, .far = Reads::behind});
}
void a_relay_both_ways() {
    relay({.there = 64 * MiB, .back = 64 * MiB});
    relay({.options = small(), .there = 16 * MiB, .back = 16 * MiB});
}
// As with every push-back: more than fits waits for ever. A system may hold 32 MiB of it.
void a_relay_whose_sides_both_send_first() {
    Relay what{.there = 256 * MiB, .back = 256 * MiB, .near = Reads::behind, .far = Reads::behind, .comes = Relay::waits};
    what.options.notice_after = 100ms;
    relay(what);
}
void a_relay_that_heeds_no_pressure() {
    relay({.heeds = false, .there = 48 * MiB, .back = 48 * MiB, .far = Reads::never, .comes = Relay::fails});
}
void a_relay_whose_far_side_never_reads() {
    Relay what{.there = 32 * MiB, .far = Reads::never, .comes = Relay::waits};
    what.options.notice_after = 100ms;
    relay(what);
}
void a_relay_that_makes_ten_times_as_much() {
    relay({.there = 8 * MiB, .far = Reads::pressed, .times = 10});
}
void a_relay_that_answers_a_cycle_later() {
    relay({.there = 32 * MiB, .far = Reads::pressed, .lag = 1});
    // STDSOCKET-23 promises nothing here: a piece more is on its way, of 2.5 MiB.
    Relay ten{.there = 8 * MiB, .far = Reads::pressed, .times = 10, .lag = 1};
    ten.options.max_unsent = 32 * MiB;
    relay(ten);
}

// ---- Many into one, and one to many ----

// `count` streams passed on into one, whose other side reads once it is known to be behind.
void crowd(int count, bool heeds, TcpSocketsOptions options = {}) {
    const std::int64_t into = count + 1;
    const std::size_t each = 32 * MiB / static_cast<std::size_t>(count);
    Program program(options, [&](TcpNews& news, TcpCommands& said) {
        if (news.stream == into) {
            if (!heeds || news.accepted || !news.pressure) return;
            for (std::int64_t from = 1; from < into; ++from) (*news.pressure ? said.pause : said.resume).push_back(from);
        } else if (news.piece) {
            auto send = sent_on(news, into);
            send.last = false;
            said.send.push_back(std::move(send));
        }
    });
    program.start();
    program.listen();
    auto fars = come_in(program, count + 1);
    for (int at = 0; at < count; ++at) fars[static_cast<std::size_t>(at)]->sends(each);
    if (!heeds) {
        program.wait_over(into);
        CHECK((program.said(into) == Said{"accepted", "true", "err std.socket.unsent_limit", "false", "over"}));
        return;
    }
    program.wait_pressed(into);
    Far& last = *fars.back();
    last.reads(false);
    for (std::int64_t from = 1; from < into; ++from) program.until([&] { return program.of(from).ended; });
    program.send(into, "", true);
    CHECK(last.has_all(each * static_cast<std::size_t>(count)));
    CHECK(!program.told(into).failed);
}

void three_streams_into_one() { crowd(3, true); }
void a_crowd_of_40_into_one() { crowd(40, true); }
void a_crowd_of_200_into_one() {
    crowd(200, true);
    crowd(200, true, small());
}
void three_streams_into_one_and_none_is_paused() { crowd(3, false); }

// One stream passed on to 40, one of which reads late. It is paused while any is behind, or
// while any but that one is: then that one alone fails.
void one_stream_to_40(bool heeds_all) {
    constexpr int count = 40;
    constexpr std::size_t size = 16 * MiB;
    std::set<std::int64_t> behind;
    Program program({}, [&](TcpNews& news, TcpCommands& said) {
        if (news.stream > 1) {
            if (news.accepted || !news.pressure || (news.stream == 2 && !heeds_all)) return;
            if (*news.pressure) {
                behind.insert(news.stream);
            } else {
                behind.erase(news.stream);
            }
            (behind.empty() ? said.resume : said.pause).push_back(1);
        } else if (news.piece) {
            const auto send = sent_on(news, 2);
            for (std::int64_t to = 2; to < 2 + count; ++to) said.send.push_back({to, send.data, send.last});
        }
    });
    program.start();
    program.listen();
    auto fars = come_in(program, count + 1);
    for (std::size_t at = 2; at <= count; ++at) fars[at]->reads();
    fars[0]->sends(size);
    if (heeds_all) {
        program.wait_pressed(2);
        fars[1]->reads();
        CHECK(fars[1]->has_all(size));
    } else {
        program.wait_failed(2);
        const auto said = program.said(2);
        CHECK(std::find(said.begin(), said.end(), "err std.socket.unsent_limit") != said.end());
    }
    for (std::size_t at = 2; at <= count; ++at) CHECK(fars[at]->has_all(size));
}
void one_stream_to_40_paused_for_all() { one_stream_to_40(true); }
void one_stream_to_40_and_one_is_not_heeded() { one_stream_to_40(false); }

// 30 that are sent back what they send, beside one whose other side never reads.
void echoes_beside_one_that_never_reads() {
    constexpr std::size_t size = 2 * MiB;
    Program program({}, echo);
    program.start();
    program.listen();
    auto fars = come_in(program, 31);
    fars[0]->sends(64 * MiB);
    program.wait_pressed(1);
    for (std::size_t at = 1; at < fars.size(); ++at) {
        fars[at]->reads();
        fars[at]->sends(size);
    }
    for (std::size_t at = 1; at < fars.size(); ++at) CHECK(fars[at]->has_all(size));
    CHECK((program.said(1).back() == "true"));
}

// An echo that makes ten times as much, to a side that reads late.
void answers_that_are_longer(bool heeds) {
    constexpr std::size_t size = 8 * MiB;
    Program program({}, [&](TcpNews& news, TcpCommands& said) {
        pass_on(news.stream, news.stream, news, said, heeds, 10);
    });
    program.start();
    program.listen();
    auto fars = come_in(program, 1);
    fars[0]->sends(size);
    program.wait_pressed(1);
    if (heeds) {
        fars[0]->reads(false);
        CHECK(fars[0]->has_all(10 * size));
        CHECK(!program.told(1).failed);
    } else {
        program.wait_failed(1);
    }
}
void answers_that_pause_what_asks() { answers_that_are_longer(true); }
void answers_that_pause_nothing() { answers_that_are_longer(false); }

// A relay whose far side reads only while it is behind, so that the pressure comes and goes,
// and small echoes beside it.
void an_echo_beside_pressure_that_comes_and_goes() {
    std::mutex mutex;
    Far* reads = nullptr;
    Program program({}, [&](TcpNews& news, TcpCommands& said) {
        if (news.stream == 3) return echo(news, said);
        if (news.stream == 2 && news.pressure) {
            const std::lock_guard lock(mutex);
            if (reads != nullptr) reads->let_read(*news.pressure);
        }
        pass_on(1, 2, news, said);
    });
    program.start();
    program.listen();
    auto fars = come_in(program, 3);
    {
        const std::lock_guard lock(mutex);
        reads = fars[1].get();
        reads->let_read(false);
    }
    fars[1]->reads();
    fars[0]->sends(std::size_t{1} << 40);  // more than it will ever send
    for (int turn = 1; turn <= 5; ++turn) {
        for (int each = 0; each < 20; ++each) {
            CHECK(fars[2]->send("ping"));
            CHECK(fars[2]->read(4) == "ping");
        }
        program.until([&] { return program.of(2).presses >= turn; });
    }
    CHECK(!program.told(2).failed);
    const std::lock_guard lock(mutex);
    reads = nullptr;
}

// Something that makes a value in every cycle. It fails its stream where it does not look at
// the pressure, and leaves values out where it does.
void a_publisher(bool heeds) {
    bool behind = false;
    std::mutex mutex;
    Far* reads = nullptr;
    Program program({}, [&](TcpNews& news, TcpCommands& said) {
        const std::lock_guard lock(mutex);
        if (news.stream == 2 && news.pressure) {
            behind = *news.pressure;
            if (reads != nullptr) reads->let_read(behind);
        }
        if (news.stream == 1 && news.piece && !(heeds && behind)) {
            said.send.push_back({2, data_of(std::string(64 * KiB, 'y')), false});
        }
    });
    program.start();
    program.listen();
    auto fars = come_in(program, 2);
    fars[0]->sends(std::size_t{1} << 40);
    if (heeds) {
        {
            const std::lock_guard lock(mutex);
            reads = fars[1].get();
            reads->let_read(behind);
        }
        fars[1]->reads(false);
        program.until([&] { return program.of(2).presses >= 4; });
        CHECK(!program.told(2).failed);
        const std::lock_guard lock(mutex);
        reads = nullptr;
    } else {
        program.wait_over(2);
        CHECK((program.said(2) == Said{"accepted", "true", "err std.socket.unsent_limit", "false", "over"}));
    }
}
void a_publisher_that_leaves_values_out() { a_publisher(true); }
void a_publisher_that_ignores_the_pressure() { a_publisher(false); }

// ---- What waits to be written ----

// One shared byte repeated as many times as needed. Count every range allocated and
// every entry it puts in the vector of block views. A bad request fails without an OOM.
struct Repeated {
    struct Counts {
        std::atomic<int> probes{0};
        std::atomic<int> ranges{0};
        std::atomic<int> views{0};
    };
    std::size_t length;
    Counts& counts;
    char byte = 'x';

    std::size_t size() const { return length; }
    std::optional<std::string_view> one_block() const {
        ++counts.probes;
        return {};
    }
    Repeated slice(std::size_t begin, std::size_t end) const {
        CHECK(begin < end && end <= length);
        ++counts.ranges;
        return {end - begin, counts};
    }
    void each_block(auto read) const {
        CHECK(length <= 5);
        if (length > 5) return;
        for (std::size_t i = 0; i < length; ++i) {
            ++counts.views;
            read(std::string_view(&byte, 1));
        }
    }
};

// STDSOCKET-4, STDSOCKET-5: a long value passes. Only one turn's views are needed
// at a time, even with fewer slots in sendmsg and another value in the same cycle.
void bounded_send_blocks() {
    Repeated::Counts counts;
    TcpSocketsOptions options;
    options.pressure_low_mark = 0;
    options.pressure_high_mark = options.max_unsent = 1;
    options.turn_bytes = 5;
    options.write_blocks = 2;
    Program program(options);
    program.start();
    program.listen();
    auto far = far_to(program.port());
    program.wait_there(1);
    TcpCommands said;
    said.send.push_back({1, TcpData::share(Repeated{13, counts}), false});
    said.send.push_back({1, data_of("end"), true});
    CHECK(counts.probes == 0 && counts.ranges == 0 && counts.views == 0);
    program.ask(std::move(said));
    CHECK(far->read_to_end() == "xxxxxxxxxxxxxend");
    CHECK(counts.ranges == 3 && counts.views == 13);
}

// Hold the search so no write can drain the queue. The two values together would
// wrap a size_t. After pressure is delivered, an end still passes and a write after
// it takes precedence over the limit (STDSOCKET-5, STDSOCKET-10, STDSOCKET-12).
void no_blocks_for_rejected_or_dropped_sends() {
    Repeated::Counts counts;
    const auto huge = TcpData::share(Repeated{std::numeric_limits<std::size_t>::max(), counts});
    const auto go = std::make_shared<Signal>();
    Script script;
    script.options.search = [go](const std::string&) {
        go->wait();
        return TcpFound{{}, "cancelled"};
    };
    Program program(script.options);
    program.start();
    for (std::int64_t stream : {1, 2}) {
        program.connect({"held", 80});
        program.wait_there(stream);
        TcpCommands said;
        said.send.push_back({stream, huge, false});
        said.send.push_back({stream, data_of("a"), false});
        program.ask(std::move(said));
        program.settle();
        CHECK((program.said(stream) == Said{"opened", "true"}));
        TcpCommands more;
        if (stream == 2) more.send.push_back({stream, {}, true});
        more.send.push_back({stream, huge, false});
        more.send.push_back({stream, huge, false});  // after failure
        program.ask(std::move(more));
        program.settle();
        const auto error = stream == 1 ? "err std.socket.unsent_limit" : "err std.socket.write";
        CHECK((program.said(stream) == Said{"opened", "true", error, "false", "over"}));
    }
    TcpCommands late;
    late.send.push_back({1, huge, false});  // already over
    program.ask(std::move(late));
    program.settle();
    program.stop();
    go->say();
    CHECK(counts.probes == 0 && counts.ranges == 0 && counts.views == 0);
}

// What a cycle sends itself does not count (STDSOCKET-5), and an end never fails this way.
void values_longer_than_the_limit() {
    const std::size_t size = 20 * MiB;
    for (int kind = 0; kind < 4; ++kind) {
        Program program;
        program.start();
        program.listen();
        auto fars = come_in(program, 1);
        TcpCommands first;
        first.send.push_back({1, data_of(some_bytes(size)), kind == 0});
        TcpCommands second;
        std::size_t more = 0;
        if (kind == 1) {  // a short one beside it, in the same cycle
            first.send.push_back({1, data_of(two_periods().substr(size % period, 1'000)), true});
            more = 1'000;
        }
        if (kind == 2) {  // one in the next cycle, before the program can have been told
            second.send.push_back({1, data_of(two_periods().substr(size % period, 1'000)), true});
            more = 1'000;
        }
        program.ask_all({std::move(first), std::move(second)});
        program.wait_pressed(1);
        if (kind == 3) program.send(1, "", true);  // the end alone, in a later cycle
        fars[0]->reads();
        CHECK(fars[0]->has_all(size + more));
        program.until([&] { return !program.of(1).pressed; });
        CHECK((program.said(1) == Said{"accepted", "true", "false"}));
        fars[0]->end();
        program.wait_over(1);
        CHECK(!program.told(1).failed);
    }
}

// Once it was told, a short one fails the stream too, and what was sent is lost.
void a_value_behind_one_longer_than_the_limit() {
    Program program;
    program.start();
    program.listen();
    auto fars = come_in(program, 1);
    program.send(1, some_bytes(20 * MiB));
    program.wait_pressed(1);
    program.settle();
    program.send(1, "a");
    program.wait_over(1);
    CHECK((program.said(1) == Said{"accepted", "true", "err std.socket.unsent_limit", "false", "over"}));
    CHECK(has(program.told(1).message, "8388608 bytes or more wait to be written to 127.0.0.1 port "));
    // The reset can arrive behind unread bytes, as in a_stream_that_is_closed.
    fars[0]->read_to_break();
    CHECK(fars[0]->broken());
}

// The marks, to the byte, before there is a connection to write to (STDSOCKET-21).
void the_marks() {
    Script script;
    auto& options = script.options;
    options.pressure_high_mark = 10;
    options.pressure_low_mark = 4;
    options.max_unsent = 12;
    Program program(options);
    program.start();
    program.connect({"127.0.0.1", 80});
    program.wait_place(TcpPlace::asked, 1);
    program.wait_there(1);
    program.send(1, "123456789");
    program.settle();
    CHECK((program.said(1) == Said{"opened"}));
    program.send(1, "0");
    program.wait_pressed(1);
    program.settle();
    program.send(1, "ab");  // 10 waited, below the limit
    program.settle();
    CHECK((program.said(1) == Said{"opened", "true"}));
    program.send(1, "c");  // and now 12, which is the limit
    program.wait_over(1);
    CHECK((program.said(1) == Said{"opened", "true", "err std.socket.unsent_limit", "false", "over"}));
}

// A whole queue can fit in one write. Both crossings still count (STDSOCKET-21).
void pressure_in_one_write() {
    TcpSocketsOptions options;
    options.pressure_high_mark = 4;
    options.pressure_low_mark = 0;
    Program program(options);
    program.start();
    program.listen();
    auto fars = come_in(program, 1);
    program.send(1, "abcd");
    CHECK(fars[0]->read(4) == "abcd");
    program.settle();
    CHECK((program.said(1) == Said{"accepted", "true", "false"}));
}

// Bytes that are sent in the cycle that asks for the connection count as all others do: once
// they are written, nothing waits.
void bytes_sent_with_the_connection() {
    Peer peer;
    peer.listen();
    TcpSocketsOptions options;
    options.pressure_high_mark = 64 * KiB;
    options.pressure_low_mark = 32 * KiB;
    options.max_unsent = 32 * MiB;
    Program program(options);
    program.start();
    TcpCommands said;
    said.connect.push_back({{}, peer.address()});
    said.receive.push_back(1);  // the first number
    said.send.push_back({1, data_of(some_bytes(48 * MiB)), false});
    program.ask(std::move(said));
    const auto far = peer.accept();
    CHECK(far->read(48 * MiB) == some_bytes(48 * MiB));
    program.until([&] { return program.of(1).presses == 1 && !program.of(1).pressed; });
    // Now 20 MiB at most wait, which is below the limit.
    program.send(1, some_bytes(20 * MiB));
    program.until([&] { return program.of(1).presses == 2; });
    program.settle();
    program.send(1, "a", true);
    CHECK(far->read_to_end() == some_bytes(20 * MiB) + "a");
    CHECK(!program.told(1).failed);
}

// ---- What waits to be received ----

// Counts the buffers that are held.
struct Buffers {
    std::atomic<int> held{0};
    std::atomic<int> most{0};
    std::atomic<int> made{0};
};
class CountedBuffer final : public TcpBuffer {
public:
    CountedBuffer(std::shared_ptr<Buffers> buffers, std::size_t size)
        : buffers_(std::move(buffers)), bytes_(size, '\0') {
        const int now = ++buffers_->held;
        ++buffers_->made;
        for (int seen = buffers_->most; now > seen && !buffers_->most.compare_exchange_weak(seen, now);) {
        }
    }
    ~CountedBuffer() override { --buffers_->held; }
    char* data() override { return bytes_.data(); }
    std::size_t capacity() const override { return bytes_.size(); }

private:
    std::shared_ptr<Buffers> buffers_;
    std::string bytes_;
};

// While the program has not let a piece go there is no other, and no more than
// `max_queued_bytes` are read (STDSOCKET-2). No other stream waits for it.
void a_program_that_takes_long() {
    const auto buffers = std::make_shared<Buffers>();
    TcpSocketsOptions options;
    options.max_queued_bytes = MiB;
    options.buffer = [buffers] { return std::make_unique<CountedBuffer>(buffers, 8 * KiB); };
    {
        Program program(options, [](TcpNews& news, TcpCommands& said) {
            if (news.stream == 2) echo(news, said);
        });
        program.start();
        program.listen();
        auto fars = come_in(program, 2);
        program.keep_tokens();
        fars[0]->sends(16 * MiB);
        program.wait_bytes(1, 1);
        program.settle();
        const auto taken = program.told(1).bytes;
        CHECK(taken <= 256 * KiB);
        CHECK(fars[1]->send("ping"));
        CHECK(fars[1]->read(4) == "ping");
        program.settle();
        CHECK(program.told(1).bytes == taken);
        CHECK(buffers->most <= static_cast<int>(MiB / (8 * KiB)) + 4);
        program.let_tokens_go();
        program.until([&] { return program.of(1).ended; });
        CHECK(program.told(1).bytes == 16 * MiB);
        CHECK(program.told(1).data.substr(0, MiB) == some_bytes(MiB));
    }
    CHECK(buffers->held == 0 && buffers->made > 0);
}

// A buffer may be as small as a byte, or larger than a piece.
void buffers_of_other_sizes() {
    for (const std::size_t size : {std::size_t{1}, std::size_t{3}, 100 * KiB}) {
        TcpSocketsOptions options;
        options.max_piece = 40;
        options.buffer = [size, buffers = std::make_shared<Buffers>()] {
            return std::make_unique<CountedBuffer>(buffers, size);
        };
        Program program(options, echo);
        program.start();
        program.listen();
        auto fars = come_in(program, 1);
        fars[0]->reads();
        fars[0]->sends(5'000);
        CHECK(fars[0]->has_all(5'000));
    }
}

// A `true` goes ahead of the bytes of every stream, and none follow until the cycle that
// took it has ended (STDSOCKET-21).
void no_piece_while_a_true_is_on_its_way() {
    Program program;
    program.start();
    program.listen();
    auto fars = come_in(program, 2);
    program.keep_tokens();
    program.send(1, some_bytes(20 * MiB));
    program.wait_pressed(1);
    CHECK(fars[1]->send("a"));
    program.settle();
    CHECK((program.said(2) == Said{"accepted"}));
    // An end with nothing before it is no piece of bytes, and waits for nothing.
    fars[0]->end();
    program.until([&] { return program.of(1).ended; });
    program.let_tokens_go();
    program.wait_bytes(2, 1);
}

// While paused nothing comes, also not to a program that begins to receive. An end with no
// bytes before it comes at once (STDSOCKET-22).
void a_paused_stream() {
    Program program;
    program.start();
    program.listen();
    auto fars = come_in(program, 2);
    for (const std::int64_t stream : {1, 2}) program.say(&TcpCommands::pause, stream);
    program.settle();
    CHECK(fars[0]->send("abc"));
    fars[0]->end();
    fars[1]->end();
    program.until([&] { return program.of(2).ended; });
    program.settle();
    CHECK((program.said(1) == Said{"accepted"}));
    CHECK((program.said(2) == Said{"accepted", "end"}));
    program.say(&TcpCommands::resume, 1);
    program.until([&] { return program.of(1).ended; });
    CHECK((program.said(1) == Said{"accepted", "ok abc", "end"}));
}

// As the socket stands in a run whose cycles are slower than the network: `give` waits for
// room, and what the program sends meanwhile gets through all the same.
void a_program_with_little_room() {
    Program program({}, echo);
    program.max_pending = 1;
    program.start();
    program.listen();
    auto fars = come_in(program, 8);
    program.hold(true);
    for (auto& far : fars) far->sends(MiB);
    for (auto& far : fars) far->reads();
    program.send(1, "");
    program.hold(false);
    for (auto& far : fars) CHECK(far->has_all(MiB));
}

// No more is read than may be, also by the first read (STDSOCKET-2).
void no_more_is_read_than_may_be() {
    TcpSocketsOptions options;
    options.max_queued_bytes = 2;
    Program program(options);
    program.start();
    program.listen();
    auto fars = come_in(program, 1);
    program.say(&TcpCommands::pause, 1);
    program.settle();
    send_and_leave(program, *fars[0], 1, "abcde");
    program.keep_tokens();
    program.say(&TcpCommands::resume, 1);
    program.wait_bytes(1, 1);
    program.settle();
    CHECK((program.said(1) == Said{"accepted", "ok ab"}));
    program.let_tokens_go();
    program.wait_bytes(1, 5);
    CHECK((program.said(1) == Said{"accepted", "ok abcde"}));
}

// ---- Streams that break ----

// The far side of a relay breaks while it is behind. The `false` comes with that, so the
// near side goes on.
void a_far_side_that_breaks_while_it_is_behind() {
    constexpr std::size_t size = 48 * MiB;
    Program program({}, [](TcpNews& news, TcpCommands& said) { pass_on(1, 2, news, said); });
    program.start();
    program.listen();
    auto fars = come_in(program, 2);
    fars[0]->sends(size);
    program.wait_pressed(2);
    program.settle();
    CHECK(program.told(1).bytes < 24 * MiB);
    fars[1]->reset();
    program.wait_over(2);
    const auto told = program.told(2);
    CHECK((told.said == Said{"accepted", "true", "err std.socket.read", "false", "over"} ||
           told.said == Said{"accepted", "true", "err std.socket.write", "false", "over"}));
    program.until([&] { return program.of(1).ended; });
    CHECK(program.told(1).bytes == size);
}

// The near side breaks while it is paused: with nothing before it this is told at once, and
// else behind the bytes.
void a_near_side_that_breaks_while_it_is_paused() {
    for (const bool bytes : {false, true}) {
        Program program;
        program.start();
        program.listen();
        auto fars = come_in(program, 1);
        CHECK(fars[0]->send("a"));
        program.wait_bytes(1, 1);
        program.say(&TcpCommands::pause, 1);
        program.settle();
        if (bytes) send_and_leave(program, *fars[0], 1, "bcd");
        fars[0]->reset();
        std::string given = "ok a";
        if (bytes) {
            program.wait_place(TcpPlace::released, 1);
            program.settle();
            // Other systems may drop the bytes that a reset finds unread. Nothing is before
            // the failure then.
            const bool kept = program.said(1) == Said{"accepted", "ok a"};
#ifdef __linux__
            CHECK(kept);
#endif
            if (kept) given = "ok abcd";
            program.say(&TcpCommands::resume, 1);
        }
        program.wait_over(1);
        CHECK((program.said(1) == Said{"accepted", given, "err std.socket.read", "over"}));
    }
}

// The same where this side has ended before, which the system may tell of as it tells of a
// break.
void a_side_that_breaks_after_this_one_has_ended() {
    for (const bool bytes : {false, true}) {
        Program program;
        program.start();
        program.listen();
        auto fars = come_in(program, 1);
        program.say(&TcpCommands::pause, 1);
        program.send(1, "", true);
        CHECK(fars[0]->read_to_end().empty());
        program.settle();
        if (bytes) send_and_leave(program, *fars[0], 1, "abc");
        fars[0]->reset();
        program.wait_place(TcpPlace::released, 1);
        program.settle();
        if (bytes) program.say(&TcpCommands::resume, 1);
        program.wait_over(1);
        const Said said = program.said(1);
        bool right = said == (bytes ? Said{"accepted", "ok abc", "err std.socket.read", "over"}
                                    : Said{"accepted", "err std.socket.read", "over"});
#ifndef __linux__
        // Other systems may drop the bytes that a reset finds unread.
        right = right || said == Said{"accepted", "err std.socket.read", "over"};
#endif
        CHECK(right);
    }
}

// The other side ends while the stream is paused, behind bytes. Linux tells of that again
// and again once this side has ended too. It is no failure, and the socket does not go
// round for it.
void a_side_that_ends_while_it_is_paused() {
    for (const bool both : {false, true}) {
        Program program;
        program.start();
        program.listen();
        auto fars = come_in(program, 2);
        if (both) {
            program.send(1, "", true);
            CHECK(fars[0]->read_to_end().empty());
        }
        program.say(&TcpCommands::pause, 1);
        program.settle();
        send_and_leave(program, *fars[0], 1, "abc");
        fars[0]->end();
        wait_for_the_network(program, *fars[1], 2);
#ifdef __linux__
        // The socket must leave a hung-up descriptor out of its next wait.
        if (both) program.wait_place(TcpPlace::quiet, 1);
#endif
        CHECK((program.said(1) == Said{"accepted"}));
        program.say(&TcpCommands::resume, 1);
        program.until([&] { return program.of(1).ended; });
        if (!both) program.send(1, "", true);
        program.wait_over(1);
        CHECK((program.said(1) == Said{"accepted", "ok abc", "end", "over"}));
    }
}

// It ends and then breaks, all while the stream is paused. The socket finds that at once.
// Bytes were before it, so nothing comes until the stream is resumed (STDSOCKET-22). Then it
// is told as broken, and of the end before that nothing is said.
void a_side_that_ends_and_then_breaks_while_it_is_paused() {
    Program program;
    program.start();
    program.listen();
    auto fars = come_in(program, 2);
    program.say(&TcpCommands::pause, 1);
    program.settle();
    send_and_leave(program, *fars[0], 1, "abc");
    fars[0]->end();
    wait_for_the_network(program, *fars[1], 2);
    fars[0]->reset();
    program.wait_place(TcpPlace::released, 1);
    program.settle();
    // Other systems may drop the bytes that a reset finds unread. Nothing is before the
    // failure then, and it comes at once.
    const bool kept = program.said(1) == Said{"accepted"};
#ifdef __linux__
    CHECK(kept);
#endif
    if (kept) program.say(&TcpCommands::resume, 1);
    program.wait_over(1);
    CHECK((program.said(1) == (kept ? Said{"accepted", "ok abc", "err std.socket.read", "over"}
                                    : Said{"accepted", "err std.socket.read", "over"})));
}

#ifdef __linux__
// Both sides have ended, and what this one wrote is still on its way when the other breaks.
// The socket has ceased to ask by then, so it hears of that when the stream reads again. It
// is told as broken, and not as ended: bytes were lost. Only here, since how much a system
// takes, and whether it tells of such a break, is its own.
void a_side_that_breaks_after_both_have_ended() {
    Program program;
    program.start();
    program.listen();
    auto fars = come_in(program, 2);
    program.say(&TcpCommands::pause, 1);
    program.settle();
    send_and_leave(program, *fars[0], 1, "abc");
    fars[0]->end();
    wait_for_the_network(program, *fars[1], 2);
    program.send(1, some_bytes(512 * KiB), true);
    program.settle();
    CHECK(program.times(TcpPlace::full, 1) == 0);
    fars[0]->reset();
    wait_for_the_network(program, *fars[1], 2);
    program.say(&TcpCommands::resume, 1);
    program.wait_over(1);
    CHECK((program.said(1) == Said{"accepted", "ok abc", "err std.socket.read", "over"}));
}
#endif

// A break behind an end that was given is told at once, though the program writes nothing.
// It is a failure to write (STDSOCKET-12).
void a_side_that_breaks_after_its_end_was_given() {
    for (const bool paused : {false, true}) {
        Program program;
        program.start();
        program.listen();
        auto fars = come_in(program, 1);
        fars[0]->end();
        program.until([&] { return program.of(1).ended; });
        if (paused) program.say(&TcpCommands::pause, 1);
        program.settle();
        fars[0]->reset();
        program.wait_over(1);
        CHECK((program.said(1) == Said{"accepted", "end", "err std.socket.write", "over"}));
    }
}

// A stream breaks behind bytes that nobody receives. A program that sends on it, or that
// has left it, hears of that at once: it may never receive them (STDSOCKET-11).
void a_stream_that_breaks_and_nobody_receives_it() {
    for (const bool sends : {false, true}) {
        Program program;
        program.receives = false;
        program.start();
        program.listen();
        auto fars = come_in(program, 1);
        if (sends) {
            program.send(1, "a");
            CHECK(fars[0]->read(1) == "a");
        } else {
            program.say(&TcpCommands::receive, 1);
            program.say(&TcpCommands::leave, 1);
        }
        program.settle();
        send_and_leave(program, *fars[0], 1, "bcd");
        fars[0]->reset();
        program.wait_over(1);
        CHECK((program.said(1) == Said{"accepted", "err std.socket.read", "over"}));
    }
}

// One that nothing has used yet keeps them: they are there when the program begins to
// receive it, and go when it only sends.
void a_stream_that_breaks_before_it_is_used() {
    for (const bool sends : {false, true}) {
        Program program;
        program.receives = false;
        program.start();
        program.listen();
        auto fars = come_in(program, 1);
        program.settle();
        send_and_leave(program, *fars[0], 1, "bcd");
        fars[0]->reset();
        program.wait_place(TcpPlace::released, 1);
        program.settle();
        // Other systems may drop the bytes that a reset finds unread.
        const bool kept = program.said(1) == Said{"accepted"};
#ifdef __linux__
        CHECK(kept);
#endif
        if (sends) {
            program.send(1, "a");
        } else {
            program.say(&TcpCommands::receive, 1);
        }
        program.wait_over(1);
        if (kept && !sends) {
            CHECK((program.said(1) == Said{"accepted", "ok bcd", "err std.socket.read", "over"}));
        } else {
            CHECK((program.said(1) == Said{"accepted", "err std.socket.read", "over"}));
        }
    }
}

// One that broke behind bytes still counts, until they are taken: others come in only then
// (STDSOCKET-28).
void a_stream_that_breaks_counts_while_its_bytes_wait() {
    TcpSocketsOptions options;
    options.max_connections = 1;
    Program program(options);
    program.receives = false;
    program.start();
    program.listen();
    auto fars = come_in(program, 1);
    program.settle();
    send_and_leave(program, *fars[0], 1, "bcd");
    fars[0]->reset();
    program.wait_place(TcpPlace::released, 1);
    program.settle();
    const auto next = far_to(program.port());
    CHECK(next->send("e"));
    program.settle();
    // Other systems may drop the bytes that a reset finds unread. It does not wait then.
    const bool kept = program.said(1) == Said{"accepted"};
#ifdef __linux__
    CHECK(kept);
#endif
    if (kept) CHECK(program.said(2).empty());
    program.say(&TcpCommands::receive, 1);
    program.wait_over(1);
    program.wait_there(2);
    program.say(&TcpCommands::receive, 2);
    program.wait_bytes(2, 1);
    CHECK((program.said(2) == Said{"accepted", "ok e"}));
}

// The same while the program has the last of them, in a cycle that lasts. It breaks before
// the piece is given, or after.
void a_stream_that_breaks_counts_while_a_piece_is_out() {
    for (const bool before : {false, true}) {
        TcpSocketsOptions options;
        options.max_connections = 1;
        Program program(options);
        program.start();
        program.listen();
        auto fars = come_in(program, 1);
        program.keep_tokens();
        bool kept = true;
        if (before) {
            program.say(&TcpCommands::pause, 1);
            program.settle();
            send_and_leave(program, *fars[0], 1, "a");
            fars[0]->reset();
            program.wait_place(TcpPlace::released, 1);
            program.settle();
            // Other systems may drop the bytes that a reset finds unread.
            kept = program.said(1) == Said{"accepted"};
#ifdef __linux__
            CHECK(kept);
#endif
            program.say(&TcpCommands::resume, 1);
            if (kept) program.wait_bytes(1, 1);
        } else {
            CHECK(fars[0]->send("a"));
            program.wait_bytes(1, 1);
            fars[0]->reset();
            program.wait_place(TcpPlace::released, 1);
        }
        const auto next = far_to(program.port());
        CHECK(next->send("e"));
        program.settle();
        if (kept) {
            CHECK((program.said(1) == Said{"accepted", "ok a"}));
            CHECK(program.said(2).empty());
        }
        program.let_tokens_go();
        program.wait_bytes(2, 1);
        CHECK((program.said(2) == Said{"accepted", "ok e"}));
        CHECK((program.said(1) == (kept ? Said{"accepted", "ok a", "err std.socket.read", "over"}
                                        : Said{"accepted", "err std.socket.read", "over"})));
    }
}

// Hold `give`, let `far` send `"a"` and be read into stream `number`, pause `number`,
// then let `give` proceed so the piece arrives behind the pause.
void pause_with_piece_on_its_way(Program& program, Far& far, std::int64_t number = 1) {
    program.settle();
    program.hold(true);
    CHECK(far.send("a"));
    program.wait_place(TcpPlace::read, number);
    program.settle();
    program.say(&TcpCommands::pause, number);
    program.settle();
    program.hold(false);
    program.wait_bytes(number, 1);
}

// A piece that was on its way at the pause waits in `tcp_service`. Its stream counts until the
// service says that the program has taken it, also over a restart (STDSOCKET-28).
void a_stream_counts_while_the_service_keeps_a_piece() {
    for (const bool restarts : {false, true}) {
        TcpSocketsOptions options;
        options.max_connections = 1;
        Program program(options);
        program.says_taken = false;
        program.start();
        program.listen();
        auto fars = come_in(program, 1);
        pause_with_piece_on_its_way(program, *fars[0]);
        if (restarts) {
            program.settle();
            program.stop();
            program.start();
            program.listen();
        } else {
            fars[0]->reset();
        }
        program.wait_over(1);
        CHECK((program.said(1) == Said{"accepted", "ok a", "err std.socket.read", "over"}));
        const auto next = far_to(program.port(restarts ? 1 : 0));
        program.settle();
        const std::int64_t second = restarts ? 3 : 2;  // the listener that failed has a number
        CHECK(program.said(second).empty());
        program.say(&TcpCommands::taken, 1);
        program.wait_there(second);
        CHECK((program.said(second) == Said{"accepted"}));
    }
}

// The word comes before the connects of its cycle: a program that connects again as it hears
// of the failure has room.
void a_place_that_is_free_with_the_connect() {
    Peer peer;
    peer.listen();
    TcpSocketsOptions options;
    options.max_connections = 1;
    Program program(options);
    program.says_taken = false;
    program.start();
    program.connect(peer.address());
    const auto far = peer.accept();
    program.wait_there(1);
    pause_with_piece_on_its_way(program, *far);
    far->reset();
    program.wait_over(1);
    TcpCommands again;
    again.taken.push_back(1);
    again.connect.push_back({{}, peer.address()});
    program.ask(std::move(again));
    const auto next = peer.accept();
    CHECK(next->send("b"));
    program.wait_bytes(2, 1);
    CHECK((program.said(2) == Said{"opened", "ok b"}));
}

// A paused stream whose piece token is still held across a restart keeps its place in the new
// run until both the token and `taken` (or `taken` first) resolve it (STDSOCKET-28).
void a_restart_keeps_a_paused_claim_whose_token_is_out() {
    for (const bool taken_before_token : {false, true}) {
        Peer peer;
        peer.listen();
        TcpSocketsOptions options;
        options.max_connections = 1;
        Program program(options);
        program.says_taken = false;
        program.start();
        program.connect(peer.address());
        const auto far = peer.accept();
        program.wait_there(1);
        program.keep_tokens();
        pause_with_piece_on_its_way(program, *far);
        program.stop();
        program.start();
        program.wait_over(1);
        CHECK((program.said(1) == Said{"opened", "ok a", "err std.socket.read", "over"}));
        // Still holds the slot while the old token is out.
        program.connect(peer.address());
        program.wait_over(2);
        CHECK((program.said(2) == Said{"opened", "err std.socket.connect", "over"}));
        if (taken_before_token) {
            program.say(&TcpCommands::taken, 1);
            program.settle();
            program.connect(peer.address());
            const auto next = peer.accept();
            CHECK(next->send("b"));
            program.wait_bytes(3, 1);
            CHECK((program.said(3) == Said{"opened", "ok b"}));
            // Letting the old token go afterwards must not re-reserve stream 1.
            program.let_tokens_go();
            program.settle();
        } else {
            program.let_tokens_go();
            program.settle();
            // After token release it is kept until `taken`.
            program.connect(peer.address());
            program.wait_over(3);
            CHECK((program.said(3) == Said{"opened", "err std.socket.connect", "over"}));
            program.say(&TcpCommands::taken, 1);
            program.settle();
            program.connect(peer.address());
            const auto next = peer.accept();
            CHECK(next->send("b"));
            program.wait_bytes(4, 1);
            CHECK((program.said(4) == Said{"opened", "ok b"}));
        }
    }
}

// After the other side's end it is a failure to write (STDSOCKET-12).
void a_write_after_the_other_side_has_gone() {
    Program program;
    program.start();
    program.listen();
    auto fars = come_in(program, 1);
    fars[0]->end();
    program.until([&] { return program.of(1).ended; });
    fars[0]->reset();
    program.send(1, some_bytes(MiB));
    program.wait_over(1);
    CHECK((program.said(1) == Said{"accepted", "end", "err std.socket.write", "over"}));
}

// A failure comes behind the bytes that arrived before it, though nobody had read them.
void bytes_before_a_failure() {
    Program program;
    program.start();
    program.listen();
    auto fars = come_in(program, 1);
    program.send(1, "", true);
    CHECK(fars[0]->read_to_end().empty());
    TcpCommands said;
    said.pause.push_back(1);
    program.ask(std::move(said));
    program.settle();
    CHECK(fars[0]->send(some_bytes(50'000)));
    fars[0]->end_and_leave();
    program.settle();
    program.send(1, "too late");
    program.wait_place(TcpPlace::released, 1);
    program.settle();
    CHECK((program.said(1) == Said{"accepted"}));
    program.say(&TcpCommands::resume, 1);
    program.wait_over(1);
    CHECK(program.told(1).data == some_bytes(50'000));
    CHECK(program.said(1)[2] == "err std.socket.write");
}

// Many more of them than may be read (STDSOCKET-2). The rest stays with the system until there
// is room, and the connection is kept for it. It goes at once where nobody will take it.
void more_bytes_before_a_failure_than_may_be_read() {
    constexpr std::size_t size = 2'000;
    enum { resumes, leaves, finishes, closes, stops };
    for (const auto then : {resumes, leaves, finishes, closes, stops}) {
        const auto buffers = std::make_shared<Buffers>();
        TcpSocketsOptions options;
        options.max_connections = 1;
        options.max_queued_bytes = 2;
        options.max_piece = 1;
        options.buffer = [buffers] { return std::make_unique<CountedBuffer>(buffers, 8); };
        Program program(options);
        program.start();
        program.listen();
        auto fars = come_in(program, 1);
        program.send(1, "", true);
        CHECK(fars[0]->read_to_end().empty());
        program.say(&TcpCommands::pause, 1);
        program.settle();
        CHECK(fars[0]->send(some_bytes(size)));
        fars[0]->end_and_leave();
        program.settle();
        program.send(1, "too late");
        program.settle();
        CHECK((program.said(1) == Said{"accepted"}));
        CHECK(!program.was_at(TcpPlace::released, 1));
        const auto next = far_to(program.port());
        program.settle();
        CHECK(program.said(2).empty());
        if (then == resumes) program.say(&TcpCommands::resume, 1);
        if (then == leaves) program.say(&TcpCommands::leave, 1);
        if (then == finishes) program.say(&TcpCommands::finish, 1);
        if (then == closes) program.say(&TcpCommands::close, 1);
        if (then == stops) {
            program.stop();
            CHECK(next->read_to_end().empty());  // the listener has gone, and it with that
        } else {
            program.wait_over(1);
            program.wait_there(2);
        }
        program.wait_place(TcpPlace::released, 1);
        // Two that are read, and one that is kept for its memory.
        CHECK(buffers->most <= 3);
        const auto told = program.told(1);
        if (then == resumes) CHECK(told.data == some_bytes(size));
        if (then == resumes || then == leaves || then == finishes) {
            CHECK(told.said.size() == (then == resumes ? 4u : 3u));
            CHECK(told.said[told.said.size() - 2] == "err std.socket.write");
        }
        if (then == closes) CHECK((told.said == Said{"accepted", "over"}));
        if (then == stops) CHECK((told.said == Said{"accepted"}));
    }
}

// ---- Streams that are closed ----

void a_stream_that_is_closed() {
    Program program;
    program.start();
    program.listen();
    auto fars = come_in(program, 1);
    program.send(1, some_bytes(20 * MiB));
    program.wait_pressed(1);
    program.say(&TcpCommands::close, 1);
    program.wait_over(1);
    CHECK((program.said(1) == Said{"accepted", "true", "false", "over"}));
    CHECK(program.was_at(TcpPlace::released, 1));
    fars[0]->read_to_break();
    CHECK(fars[0]->broken());

    // Also before it is up: nothing more is asked for.
    Peer peer;
    if (!peer.never_answers()) return;
    program.connect(peer.address());
    program.wait_there(2);
    program.say(&TcpCommands::close, 2);
    program.wait_over(2);
    CHECK((program.said(2) == Said{"opened", "over"}));
}

// STDSOCKET-27: all of what was sent arrives, though the other side still sends, and nobody
// receives it. The stream is over once it is written, and closed once the other side ends.
void a_stream_that_finishes() {
    constexpr std::size_t size = 20 * MiB;
    TcpSocketsOptions options;
    options.drain_time = 1h;
    Program program(options);
    program.start();
    program.listen();
    auto fars = come_in(program, 1);
    // It sends more than the system holds, so somebody has to read it.
    program.send(1, some_bytes(size));
    program.say(&TcpCommands::finish, 1);
    fars[0]->sends(16 * MiB);
    fars[0]->reads();
    CHECK(fars[0]->has_all(size));
    program.wait_over(1);
    program.wait_place(TcpPlace::released, 1);
    CHECK(!program.told(1).failed);
}

// It waits `drain_time` for the other side's end, and no longer.
void a_side_that_does_not_end() {
    TcpSocketsOptions options;
    options.drain_time = 200ms;
    Program program(options);
    program.start();
    program.listen();
    auto fars = come_in(program, 1);
    program.send(1, "bye");
    program.settle();
    const auto before = std::chrono::steady_clock::now();
    program.say(&TcpCommands::finish, 1);
    program.wait_over(1);
    CHECK(fars[0]->read_to_end() == "bye");
    CHECK(!fars[0]->broken());
    program.wait_place(TcpPlace::released, 1);
    CHECK(std::chrono::steady_clock::now() - before >= 200ms);
}

// The same where this side's end was written long before: the time counts from when nobody
// uses the stream any longer. The other side has yet to read, and has sent what nobody read:
// if the socket closed now, the system would break the connection, and lose what was sent.
void a_side_that_does_not_end_after_an_early_end() {
    Script clock;
    auto& options = clock.options;
    options.drain_time = 300ms;
    Program program(options);
    program.start();
    program.listen();
    auto fars = come_in(program, 1);
    program.say(&TcpCommands::pause, 1);
    program.send(1, "bye", true);
    program.settle();
    send_and_leave(program, *fars[0], 1, "unread");
    clock.advance(program, options.drain_time);
    program.say(&TcpCommands::finish, 1);
    program.wait_over(1);
    clock.advance(program, options.drain_time - 1us);
    CHECK(!program.was_at(TcpPlace::released, 1));
    clock.advance(program, 1us);
    program.wait_place(TcpPlace::released, 1);
    CHECK(fars[0]->read_to_end() == "bye");
    CHECK(!fars[0]->broken());
}

// One that was never up, with nothing to send, is over at once. With bytes, it goes on.
void a_stream_that_finishes_before_it_is_up() {
    const auto go = std::make_shared<Signal>();
    Peer peer;
    peer.listen();
    TcpSocketsOptions options;
    options.search = [go](const std::string&) {
        go->wait();
        return TcpFound{{"127.0.0.1"}, {}};
    };
    Program program(options);
    program.start();
    program.connect({"a.name", peer.port()});
    program.connect({"a.name", peer.port()});
    program.wait_there(2);
    program.send(2, "all");
    for (const std::int64_t stream : {1, 2}) program.say(&TcpCommands::finish, stream);
    program.wait_over(1);
    CHECK((program.said(1) == Said{"opened", "over"}));
    go->say();
    const auto far = peer.accept();
    CHECK(far->read_to_end() == "all");
    program.wait_over(2);
    CHECK((program.said(2) == Said{"opened", "over"}));
}

// The other side takes nothing for `no_progress`: what is left is dropped, and the log says
// so. That holds for a stream that both sides end, too.
void a_side_that_takes_nothing() {
    for (const bool both_end : {false, true}) {
        TcpSocketsOptions options;
        options.no_progress = 300ms;
        Program program(options);
        program.start();
        program.listen();
        auto fars = come_in(program, 1);
        program.send(1, some_bytes(20 * MiB), both_end);
        if (both_end) {
            fars[0]->end();
        } else {
            program.say(&TcpCommands::finish, 1);
        }
        program.wait_over(1);
        program.wait_line("bytes for it are dropped");
        CHECK(program.was_at(TcpPlace::released, 1));
        CHECK(!program.told(1).failed);
    }
}

// STDSOCKET-27. Allow one byte per turn. Move time on the socket thread
// after each successful write, before it can try the next byte. The whole
// transfer exceeds the deadline, but no gap between writes reaches it.
void a_side_that_takes_little_at_a_time() {
    Script clock;
    auto& options = clock.options;
    options.no_progress = 2s;
    options.turn_bytes = 1;
    options.on_place = [&](TcpPlace place) {
        if (place.kind == TcpPlace::wrote) clock.micros += (options.no_progress / 2).count();
    };
    Program program(options);
    program.start();
    program.listen();
    auto fars = come_in(program, 1);
    TcpCommands cycle;
    cycle.send.push_back({1, data_of("abcd"), false});
    cycle.finish.push_back(1);
    program.ask(std::move(cycle));
    CHECK(fars[0]->read_to_end() == "abcd");
    program.wait_over(1);
    CHECK(program.times(TcpPlace::wrote, 1) == 4);
    CHECK(program.lines("dropped") == 0);
}

// A line in the log, once each time that nothing moves. The system may make its buffers
// larger, and take more after all: then a new time begins, whoever reads.
void nothing_moves() {
    TcpSocketsOptions options;
    options.notice_after = 100ms;
    Program program(options);
    program.start();
    program.listen();
    auto fars = come_in(program, 1);
    program.send(1, some_bytes(20 * MiB));
    program.wait_line("has taken nothing for");
    CHECK(fars[0]->read(8 * MiB).size() == 8 * MiB);
    // All of that is written by now, and the rest does not fit: one more line comes behind it.
    const int read = program.times(TcpPlace::wrote, 1);
    program.until([&] { return program.wrote_at_now() >= read; });
    // Another turn without progress must not repeat the notice.
    program.settle();
    const auto [lines, wrote] = program.lines_and_writes("has taken nothing for");
    CHECK(wrote.size() >= 2);
    CHECK(std::adjacent_find(wrote.begin(), wrote.end(), std::greater_equal<>()) == wrote.end());
    CHECK(lines == static_cast<int>(wrote.size()));
    CHECK(!program.told(1).failed);
}

// ---- Starts and stops ----

// What was open is told as broken, no number comes again, and a token of before changes
// nothing: with one that counts for the new start, a piece would come beside its `true`.
void a_token_let_go_after_the_next_start() {
    Program program;
    program.start();
    program.listen();
    auto fars = come_in(program, 2);
    program.keep_tokens();
    CHECK(fars[0]->send("a"));
    program.wait_bytes(1, 1);
    program.send(2, some_bytes(20 * MiB));
    program.wait_pressed(2);
    program.settle();
    program.stop();
    program.start();
    program.wait_over(1);
    program.wait_over(2);
    program.wait_over(3);
    CHECK((program.said(1) == Said{"accepted", "ok a", "err std.socket.read", "over"}));
    CHECK((program.said(2) == Said{"accepted", "true", "err std.socket.read", "false", "over"}));
    CHECK((program.said(3) == Said{"not listening", "err std.socket.listen", "over"}));
    CHECK(has(program.told(1).message, "the socket was started again"));
    fars[0]->read_to_break();

    program.listen();
    std::vector<std::unique_ptr<Far>> later;
    for (int each = 0; each < 2; ++each) later.push_back(far_to(program.port(1)));
    program.wait_there(5);
    // Its own `true` is on its way while the tokens of before go.
    program.hold(true);
    program.send(4, some_bytes(20 * MiB));
    program.wait_place(TcpPlace::full, 4);
    program.settle();
    program.let_tokens_go();
    CHECK(later[1]->send("b"));
    program.settle();
    program.hold(false);
    program.wait_pressed(4);
    program.wait_bytes(5, 1);
    CHECK((program.said(5) == Said{"accepted", "ok b"}));
    // The count of its own bytes is right too: nothing of it was given back twice.
    later[0]->reads();
    program.send(4, "", true);
    CHECK(later[0]->has_all(20 * MiB));
}

// A stop closes all of it, though the socket is still there, and is not started again
// (STDSOCKET-11).
void a_stop_closes_everything() {
    Program program;
    program.start();
    program.listen();
    auto fars = come_in(program, 1);
    program.settle();
    program.stop();
    CHECK(fars[0]->read_to_end().empty());
    // The listeners are closed before the streams.
    CHECK(!listens(static_cast<int>(program.port())));
    CHECK((program.said(1) == Said{"accepted"}));
}

// What broke by a start after the other side's end was given is a failure to write
// (STDSOCKET-12).
void a_start_after_an_end_was_given() {
    Program program;
    program.start();
    program.listen();
    auto fars = come_in(program, 1);
    fars[0]->end();
    program.until([&] { return program.of(1).ended; });
    program.start();
    program.wait_over(1);
    CHECK((program.said(1) == Said{"accepted", "end", "err std.socket.write", "over"}));
}

// Holds one call of `give` back, and writes all of them down. It holds tokens until released.
class Holds final : public TcpSocketsOutput {
public:
    void give(TcpNews&& news) override {
        std::unique_lock lock(mutex_);
        std::string line = std::to_string(news.stream);
        if (news.opened) line += " opened";
        if (news.opened && news.opened->key) {
            line += " key " + std::to_string(*static_cast<const int*>(news.opened->key.get()));
        }
        if (news.pressure && !news.opened && !news.accepted && !news.failure) {
            line += *news.pressure ? " true" : " false";
        }
        if (news.piece) {
            line += " ";
            for (const auto& block : news.piece->blocks) line.append(block.buffer->data(), block.size);
            if (news.piece->last) line += "|";
        }
        if (news.failure) line += " " + news.failure->code;
        if (news.not_listening) line += " not listening";
        if (news.attempt && *news.attempt != 0) line += " attempt " + std::to_string(*news.attempt);
        if (news.over) line += " over";
        said_.push_back(line);
        tokens_.push_back(news.token);
        changed_.notify_all();
        changed_.wait(lock, [this] { return said_.size() != holds_; });
    }
    void log(const std::string&) override {}
    // The call of this number, from 1, does not return until another is held, or none (zero).
    void hold(std::size_t number) {
        const std::lock_guard lock(mutex_);
        holds_ = number;
        changed_.notify_all();
    }
    void release_tokens() {
        const std::lock_guard lock(mutex_);
        tokens_.clear();
    }
    Said wait_for(std::size_t calls) {
        std::unique_lock lock(mutex_);
        CHECK(changed_.wait_for(lock, 5s, [&] { return said_.size() >= calls; }));
        return said_;
    }

private:
    std::mutex mutex_;
    std::condition_variable changed_;
    std::size_t holds_ = 0;
    Said said_;
    std::vector<std::shared_ptr<void>> tokens_;
};

void distinct_numbers_across_bindings() {
    Holds first, second;
    hgl_std::TcpSockets a({}, first), b({}, second);
    a.start();
    b.start();
    TcpCommands batch;
    batch.connect.push_back({{}, {"invalid", -1}});
    batch.listen.push_back({"invalid", -1});
    a.send(batch);
    b.send(batch);
    const auto left = first.wait_for(5);
    const auto right = second.wait_for(5);
    std::set<std::int64_t> numbers;
    for (const auto& trace : {left, right}) {
        for (const auto& line : trace) {
            if (has(line, " opened") || has(line, " not listening")) numbers.insert(std::stoll(line));
        }
    }
    CHECK(numbers.size() == 4);
}

void local_pair(int (&pair)[2]) {
    need(::socketpair(AF_UNIX, SOCK_STREAM, 0, pair) == 0, "socketpair");
    need(::fcntl(pair[0], F_SETFL, O_NONBLOCK) == 0, "nonblocking pair");
}

// Log before the first write, while SIZE_MAX shared bytes and one more wait.
void a_wide_byte_count() {
    Script script;
    Repeated::Counts counts;
    int pair[2];
    local_pair(pair);
    script.options.pending_socket = [&] { return pair[0]; };
    script.options.turn_bytes = 5;
    script.options.notice_after = 0s;
    {
        Program program(script.options);
        program.start();
        TcpCommands start;
        start.connect.push_back({{}, {"127.0.0.1", 80}});
        start.send.push_back({1, TcpData::share(Repeated{std::numeric_limits<std::size_t>::max(), counts}), false});
        start.send.push_back({1, data_of("a"), false});
        program.ask(std::move(start));
        program.wait_place(TcpPlace::wrote, 1);
        CHECK(program.lines("18446744073709551616 bytes wait for it") == 1);
    }
    ::close(pair[1]);
}

// A full connector holds the first piece. Use local pairs in place of TCP so
// neither the network nor a clock decides when the second stream can move.
void a_long_cycle() {
    Script script;
    int pairs[2][2];
    for (auto& pair : pairs) local_pair(pair);
    int next = 0;
    script.options.pending_socket = [&] { return pairs[next++][0]; };
    script.options.max_queued_bytes = 1;
    script.options.pressure_low_mark = 0;
    script.options.pressure_high_mark = 2;
    std::mutex mutex;
    std::condition_variable changed;
    int reads = 0;
    int writes = 0;
    int forwarded = 0;
    int settled = 0;
    script.options.on_place = [&](TcpPlace place) {
        const std::lock_guard lock(mutex);
        if (place.kind == TcpPlace::forwarded) ++forwarded;
        if (place.kind == TcpPlace::waiting) settled = forwarded;
        if (place.number == 2 && place.kind == TcpPlace::read) ++reads;
        if (place.number == 2 && place.kind == TcpPlace::wrote) ++writes;
        changed.notify_all();
    };
    const auto until = [&](auto ready) {
        std::unique_lock lock(mutex);
        CHECK(changed.wait_for(lock, 5s, ready));
    };
    Holds output;
    output.hold(3);
    {
        ScriptedSockets sockets(script.options, output);
        sockets.start();
        TcpCommands start;
        start.connect.resize(2, {{}, {"127.0.0.1", 80}});
        start.receive = {1, 2};
        sockets.send(std::move(start));
        need(::write(pairs[0][1], "a", 1) == 1, "first write");
        output.wait_for(3);
        script.micros += 1'000'000;
        need(::write(pairs[1][1], "bc", 2) == 2, "second write");
        int sent = 0;
        const auto write = [&](TcpCommands commands, const std::string& bytes) {
            commands.send.push_back({2, data_of(bytes), false});
            sockets.send(std::move(commands));
            ++sent;
            until([&] { return writes >= sent; });
            char got[2]{};
            const auto n = ::recv(pairs[1][1], got, sizeof got, MSG_DONTWAIT);
            CHECK(n == static_cast<ssize_t>(bytes.size()) && std::string_view(got, n) == bytes);
        };
        write({}, "x");
        until([&] { return reads == 1; });

        // Pause after b was read. Drain the sender, then use a refusal
        // as a marker. No piece may precede it while paused.
        TcpCommands pause;
        pause.pause.push_back(2);
        write(std::move(pause), "y");
        output.hold(4);
        until([&] { return settled >= 3; });
        TcpCommands refuse;
        refuse.connect.push_back({{}, {"127.0.0.1", 0}});
        sockets.send(refuse);
        Said expected{"1 opened", "2 opened", "1 a", "3 opened"};
        CHECK(output.wait_for(4) == expected);

        // Resume with the sender still held. Each write crosses both
        // marks in its own turn. Only one high and final low need delivery.
        TcpCommands resume;
        resume.resume.push_back(2);
        write(std::move(resume), "z");
        for (int i = 0; i < 32; ++i) write({}, "xy");
        sockets.send(refuse);
        // Listener failures belong to the current subscription. Dropping
        // the subscription must also release its unoffered events.
        for (int port = -1; port >= -8; --port) {
            TcpCommands listen;
            listen.attempt = 60 - port;
            listen.listen.push_back({"127.0.0.1", port});
            sockets.send(std::move(listen));
            TcpCommands leave;
            leave.unlisten.push_back({"127.0.0.1", port});
            write(std::move(leave), "x");
        }
        output.hold(0);
        expected.insert(expected.end(), {"3 std.socket.connect", "3 over", "2 true", "2 false",
                                         "4 opened", "4 std.socket.connect", "4 over"});
        CHECK(output.wait_for(expected.size()) == expected);
        until([&] { return settled >= static_cast<int>(expected.size()); });
        output.release_tokens();  // pressure acknowledged, b may now leave
        expected.push_back("2 b");
        CHECK(output.wait_for(expected.size()) == expected);
        // The socket drained the completion wake for b and returned to
        // poll. Only the token release below can let it read c.
        until([&] { return settled >= static_cast<int>(expected.size()); });
        {
            const std::lock_guard lock(mutex);
            CHECK(reads == 1);
        }
        output.release_tokens();
        expected.push_back("2 c");
        CHECK(output.wait_for(expected.size()) == expected);
    }
    for (auto& pair : pairs) ::close(pair[1]);
}

// Replenish the control backlog at each handoff. Both kinds must
// progress while there are still many refusals left to report.
void data_beside_refusals() {
    Script script;
    int pair[2];
    local_pair(pair);
    Signal read;
    script.options.pending_socket = [&] { return pair[0]; };
    script.options.max_piece = 1;
    script.options.on_place = [&](TcpPlace place) {
        if (place.kind == TcpPlace::read) read.say();
    };
    Holds output;
    output.hold(1);
    ScriptedSockets sockets(script.options, output);
    sockets.start();
    TcpCommands start;
    start.connect.push_back({{}, {"127.0.0.1", 80}});
    start.connect.push_back({{}, {"127.0.0.1", 0}});
    start.receive.push_back(1);
    sockets.send(std::move(start));
    need(::write(pair[1], "abcdefgh", 8) == 8, "readable stream");
    CHECK(read.within(5s));
    Said seen;
    for (std::size_t n = 1; n <= 17; ++n) {
        seen = output.wait_for(n);
        if (seen.size() != n) break;
        TcpCommands more;
        more.connect.push_back({{}, {"127.0.0.1", 0}});
        sockets.send(std::move(more));
        output.release_tokens();
        if (n < 17) output.hold(n + 1);
    }
    output.hold(0);
    CHECK(seen.size() >= 2 && seen[0] == "1 opened" && seen[1] == "2 opened");
    std::string bytes;
    for (const auto& line : seen) {
        if (line.starts_with("1 ") && line.size() == 3) bytes += line.back();
    }
    CHECK(bytes == "abcdefgh");
    CHECK(std::find(seen.begin(), seen.end(), "2 over") != seen.end());
    ::close(pair[1]);
}

// Hold the socket thread once, just before it enters poll.
struct WaitAtPoll {
    std::atomic<bool> armed = false;
    Signal waiting;
    Signal resume;

    void install(TcpSocketsOptions& options) {
        options.on_place = [this, previous = std::move(options.on_place)](TcpPlace place) {
            if (previous) previous(place);
            if (place.kind == TcpPlace::waiting && armed.exchange(false)) {
                waiting.say();
                resume.wait();
            }
        };
    }

    void hold(TcpSockets& sockets) {
        armed = true;
        sockets.send({});  // the socket may already be in poll
        CHECK(waiting.within(5s));
    }

    void release() { resume.say(); }
};

// The sender must inspect the cancellation before the socket can take
// the next batch of mail.
struct SenderFirst : WaitAtPoll {
    Signal retracted;

    void install(TcpSocketsOptions& options) {
        WaitAtPoll::install(options);
        options.on_retraction = [this] { retracted.say(); };
    }

    void release() {
        CHECK(retracted.within(5s));
        WaitAtPoll::release();
    }
};

// The first piece is already offered when the graph changes its
// eligibility. It must remain intact and wait for resume or token release.
void piece_before_claim(bool sender_first) {
    for (bool pause : {true, false}) {
        Script script;
        int pair[2];
        local_pair(pair);
        Signal offered;
        Signal proceed;
        Signal wrote;
        script.options.pending_socket = [&] { return pair[0]; };
        script.options.pressure_high_mark = pause ? 2 : 1;
        script.options.pressure_low_mark = 0;
        script.options.before_claim = [&, calls = 0]() mutable {
            if (++calls != 2) return;
            offered.say();
            proceed.wait();
        };
        script.options.on_place = [&](TcpPlace place) {
            if (place.kind == TcpPlace::wrote) wrote.say();
        };
        SenderFirst gate;
        if (sender_first) gate.install(script.options);
        Holds output;
        ScriptedSockets sockets(script.options, output);
        sockets.start();
        TcpCommands start;
        start.connect.push_back({{}, {"127.0.0.1", 80}});
        start.receive.push_back(1);
        need(::write(pair[1], "a", 1) == 1, "piece before claim");
        need(::shutdown(pair[1], SHUT_WR) == 0, "last piece");
        sockets.send(std::move(start));
        CHECK(offered.within(5s));
        if (sender_first) gate.hold(sockets);
        TcpCommands change;
        if (pause) {
            change.pause.push_back(1);
            change.connect.push_back({{}, {"127.0.0.1", 0}});
        }
        change.send.push_back({1, data_of("x"), false});
        sockets.send(std::move(change));
        if (!sender_first) CHECK(wrote.within(5s));
        proceed.say();
        if (sender_first) gate.release();
        Said expected{"1 opened"};
        if (pause) expected.insert(expected.end(), {"2 opened", "2 std.socket.connect", "2 over"});
        else expected.insert(expected.end(), {"1 true", "1 false"});
        CHECK(output.wait_for(expected.size()) == expected);
        if (pause) {
            TcpCommands resume;
            resume.resume.push_back(1);
            sockets.send(std::move(resume));
        } else {
            output.release_tokens();
        }
        expected.push_back("1 a|");
        CHECK(output.wait_for(expected.size()) == expected);
        ::close(pair[1]);
    }
}

void a_piece_before_claim() {
    piece_before_claim(false);
    piece_before_claim(true);
}

// The sender holds an opening with the failure and removal still queued.
// A free listener slot must still accept a peer and notice its first byte.
enum class CancelListener { never, queued, before_claim, sender_first };

void pending_listener(CancelListener when) {
    const bool cancel = when != CancelListener::never;
    const bool sender_first = when == CancelListener::sender_first;
    const bool hold_claim = sender_first || when == CancelListener::before_claim;
    Holds output;
    output.hold(1);
    Signal offered;
    Signal proceed;
    std::mutex mutex;
    std::condition_variable changed;
    std::int64_t port = 0;
    bool kept = false;
    bool released = false;
    int listening = 0;
    TcpSocketsOptions options;
    options.max_connections = 1;
    options.before_claim = [&, calls = 0]() mutable {
        if (hold_claim && ++calls == 4) {
            offered.say();
            proceed.wait();
        }
    };
    options.on_place = [&](TcpPlace place) {
        const std::lock_guard lock(mutex);
        if (place.kind == TcpPlace::listening) {
            port = place.number;
            ++listening;
        }
        if (place.kind == TcpPlace::released && place.number == 2) released = true;
        if (place.kind == TcpPlace::kept && place.number == 2) kept = true;
        changed.notify_all();
    };
    SenderFirst gate;
    if (sender_first) gate.install(options);
    ScriptedSockets sockets(options, output);
    sockets.start();
    TcpCommands start;
    start.connect.push_back({{}, {"127.0.0.1", 0}});
    start.attempt = 41;
    start.listen.push_back({"127.0.0.1", 0});
    sockets.send(std::move(start));
    output.wait_for(1);
    std::unique_lock lock(mutex);
    CHECK(port != 0);
    auto far = far_to(port);
    CHECK(far->send("x"));
    CHECK(changed.wait_for(lock, 5s, [&] { return kept; }));
    if (cancel) {
        lock.unlock();
        if (hold_claim) {
            output.hold(0);
            CHECK(offered.within(5s));
            if (sender_first) gate.hold(sockets);
        }
        TcpCommands leave;
        leave.unlisten.push_back({"127.0.0.1", 0});
        sockets.send(std::move(leave));
        TcpCommands again;
        again.attempt = 42;
        again.listen.push_back({"127.0.0.1", 0});
        sockets.send(std::move(again));
        if (sender_first) {
            proceed.say();
            gate.release();
        }
        lock.lock();
        CHECK(changed.wait_for(lock, 5s, [&] { return released && listening == 2; }));
    }
    const auto current = port;
    lock.unlock();
    auto replacement = cancel ? far_to(current) : nullptr;
    proceed.say();
    output.hold(0);
    CHECK((output.wait_for(4) == Said{"1 opened", "1 std.socket.connect", "1 over",
                                       cancel ? "3 attempt 42" : "2 attempt 41"}));
}

void a_listener_beside_pending_news() {
    pending_listener(CancelListener::never);
    pending_listener(CancelListener::queued);
    pending_listener(CancelListener::before_claim);
    pending_listener(CancelListener::sender_first);
}

// The failed address is still on the socket thread when unlisten
// arrives. Even an offer made after submission must respect it.
void unlisten_before_offer() {
    Script script;
    Signal opened;
    Signal prepared;
    Signal post;
    SenderFirst gate;
    script.options.on_place = [&](TcpPlace place) {
        if (place.kind == TcpPlace::forwarded) opened.say();
        if (place.kind == TcpPlace::released && place.number == 1) {
            prepared.say();
            post.wait();
        }
    };
    gate.install(script.options);
    Holds output;
    ScriptedSockets sockets(script.options, output);
    sockets.start();
    TcpCommands start;
    start.connect.push_back({{}, {"127.0.0.1", 80}});
    sockets.send(std::move(start));
    CHECK(opened.within(5s));
    TcpCommands listen;
    listen.listen.push_back({"127.0.0.1", -1});
    listen.close.push_back(1);  // stop after preparing the failure, before offering it
    sockets.send(std::move(listen));
    CHECK(prepared.within(5s));
    TcpCommands leave;
    leave.unlisten.push_back({"127.0.0.1", -1});
    sockets.send(std::move(leave));
    gate.armed = true;
    post.say();
    gate.release();
    CHECK((output.wait_for(2) == Said{"1 opened", "1 over"}));
}

// Stop before the sender claims a listener failure. The next start
// reports the address with a new key, without an old delivery after stop.
void a_stop_before_claim() {
    Script script;
    Signal offered;
    Signal resume;
    script.options.before_claim = [&] {
        offered.say();
        resume.wait();
    };
    Holds output;
    ScriptedSockets sockets(script.options, output);
    sockets.start();
    TcpCommands commands;
    commands.attempt = 19;
    commands.listen.push_back({"127.0.0.1", -1});
    sockets.send(std::move(commands));
    offered.wait();
    sockets.stop();
    resume.say();
    sockets.start();
    CHECK((output.wait_for(2) == Said{"2 std.socket.listen not listening attempt 19", "2 over"}));
}

// Each request has its own reply, with its key, also where a stop comes before the sender has
// taken its opening, or before the socket has looked at it (STDSOCKET-7).
void a_restart_keeps_every_reply() {
    Script script;
    WaitAtPoll gate;
    gate.install(script.options);
    Holds output;
    output.hold(1);
    ScriptedSockets sockets(script.options, output);
    sockets.start();
    const auto ask = [](TcpCommands& said, int key) {
        said.connect.push_back({std::make_shared<const int>(key), {"127.0.0.1", 0}});
    };
    TcpCommands said;
    for (const int key : {11, 12, 13}) ask(said, key);
    sockets.send(std::move(said));
    output.wait_for(1);
    gate.hold(sockets);
    TcpCommands unseen;
    ask(unseen, 14);
    unseen.connect.push_back({std::make_shared<const int>(15), {"127.0.0.1", 80}});
    unseen.attempt = 5;
    unseen.listen = {{"127.0.0.1", 0}, {"127.0.0.1", -1}};
    sockets.send(std::move(unseen));
    TcpCommands gone;
    gone.unlisten.push_back({"127.0.0.1", 0});
    sockets.send(std::move(gone));
    sockets.stop();
    gate.release();
    output.hold(0);
    sockets.start();
    // All openings first, and 1, whose own was told, keeps why it was refused. No connection was
    // tried for 4 and 5, so none broke.
    const Said expected{"1 opened key 11", "2 opened key 12", "3 opened key 13", "4 opened key 14",
                        "5 opened key 15",
                        "1 std.socket.connect", "1 over", "2 std.socket.connect", "2 over",
                        "3 std.socket.connect", "3 over", "4 std.socket.connect", "4 over",
                        "5 std.socket.connect", "5 over",
                        "6 std.socket.listen not listening attempt 5", "6 over"};
    CHECK(output.wait_for(expected.size()) == expected);
}

// So does a failure that waits for the token of the last piece, and is no news yet.
void a_restart_keeps_a_failure_behind_a_piece() {
    Script script;
    int pair[2];
    local_pair(pair);
    script.options.pending_socket = [&] { return pair[0]; };
    Holds output;
    ScriptedSockets sockets(script.options, output);
    sockets.start();
    TcpCommands said;
    said.connect.push_back({{}, {"127.0.0.1", 80}});
    said.receive.push_back(1);
    sockets.send(std::move(said));
    need(::write(pair[1], "a", 1) == 1, "a piece before the failure");
    output.wait_for(2);
    said = {};
    said.send.push_back({1, data_of(""), true});
    said.send.push_back({1, data_of("x"), false});
    sockets.send(std::move(said));
    // Refused behind it, so the socket has done the sends once this is told.
    said = {};
    said.connect.push_back({{}, {"127.0.0.1", 0}});
    sockets.send(std::move(said));
    CHECK((output.wait_for(5) == Said{"1 opened", "1 a", "2 opened", "2 std.socket.connect", "2 over"}));
    sockets.stop();
    sockets.start();
    const Said all = output.wait_for(7);
    CHECK(all.size() == 7 && all[5] == "1 std.socket.write" && all[6] == "1 over");
    ::close(pair[1]);
}

// Sets up a scripted stream 1 whose first piece `"a"` has its token held, followed by an
// optional second write that stays queued in the socket.
struct QueuedBehindToken {
    Script script;
    int pair[2] = {-1, -1};
    Signal first;
    Signal second;
    Holds output;
    std::unique_ptr<ScriptedSockets> sockets;

    QueuedBehindToken(std::string_view more, std::size_t max_piece = 262'144,
                      std::function<void(TcpPlace)> extra_place = {},
                      std::function<void(TcpSocketsOptions&)> customize = {}) {
        local_pair(pair);
        script.options.pending_socket = [this] { return pair[0]; };
        script.options.max_piece = max_piece;
        script.options.on_place = [this, extra = std::move(extra_place)](TcpPlace place) {
            if (place.kind == TcpPlace::read) (first.within(0s) ? second : first).say();
            if (extra) extra(place);
        };
        if (customize) customize(script.options);
        sockets = std::make_unique<ScriptedSockets>(script.options, output);
        sockets->start();
        TcpCommands said;
        said.connect.push_back({{}, {"127.0.0.1", 80}});
        said.receive.push_back(1);
        sockets->send(std::move(said));
        need(::write(pair[1], "a", 1) == 1, "a piece");
        output.wait_for(2);
        first.wait();
        if (!more.empty()) {
            need(::write(pair[1], more.data(), more.size()) == static_cast<ssize_t>(more.size()),
                 "bytes that wait");
            second.wait();
        }
    }
    ~QueuedBehindToken() {
        sockets.reset();
        if (pair[1] >= 0) ::close(pair[1]);
    }
};

// Bytes that the socket has read come before the failure, also over a restart (STDSOCKET-12).
// A stream that is paused keeps them until its resume, whenever that is said.
void a_restart_keeps_the_bytes_before_a_failure() {
    enum { before_the_stop, with_the_stop, after_the_stop, after_the_start, never_paused };
    for (const auto resumed : {before_the_stop, with_the_stop, after_the_stop, after_the_start, never_paused}) {
        for (const bool fails : {true, false}) {
            Signal failed;
            WaitAtPoll gate, next_gate;
            QueuedBehindToken q(
                "bcd", 2,
                [&](TcpPlace place) {
                    if (place.kind == TcpPlace::released) failed.say();
                },
                [&](TcpSocketsOptions& options) {
                    gate.install(options);
                    next_gate.install(options);
                });
            TcpCommands pause;
            if (resumed != never_paused) pause.pause.push_back(1);
            if (fails) {
                pause.send.push_back({1, data_of(""), true});
                pause.send.push_back({1, data_of("x"), false});
            }
            q.sockets->send(std::move(pause));
            if (fails) failed.wait();  // else the stop could come before the sends are done
            TcpCommands resume;
            resume.resume.push_back(1);
            if (resumed == before_the_stop) q.sockets->send(resume);
            gate.hold(*q.sockets);
            if (resumed == with_the_stop) q.sockets->send(resume);
            q.sockets->stop();
            gate.release();
            if (resumed == after_the_stop) q.sockets->send(resume);
            q.sockets->start();
            if (resumed == after_the_start) {
                next_gate.hold(*q.sockets);
                CHECK((q.output.wait_for(2) == Said{"1 opened", "1 a"}));
                next_gate.release();
                q.sockets->send(resume);
            }
            // What comes behind a piece waits for its token.
            for (const std::size_t given : {3, 4}) {
                q.output.wait_for(given);
                q.output.release_tokens();
            }
            const Said all = q.output.wait_for(6);
            CHECK((all == Said{"1 opened", "1 a", "1 bc", "1 d",
                               fails ? "1 std.socket.write" : "1 std.socket.read", "1 over"}));
        }
    }
}

// The same where the socket is stopped twice, and where the program has left or closed the
// stream: what waited goes then, and the next start does not wait for anybody.
void a_restart_drops_what_nobody_takes() {
    for (const auto what : {&TcpCommands::leave, &TcpCommands::finish, &TcpCommands::close}) {
        QueuedBehindToken q("b");
        TcpCommands pause;
        pause.pause.push_back(1);
        q.sockets->send(std::move(pause));
        q.sockets->stop();
        q.sockets->start();
        q.sockets->stop();
        TcpCommands left;
        (left.*what).push_back(1);
        q.sockets->send(std::move(left));
        q.sockets->start();
        CHECK((q.output.wait_for(4) == Said{"1 opened", "1 a", "1 std.socket.read", "1 over"}));
    }
}

// An observed EOF (behind buffered bytes or alone) is preserved across a restart and emitted
// before the subsequent write failure (STDSOCKET-9/12).
void a_restart_keeps_an_observed_end_before_failure() {
    for (const bool with_bytes : {true, false}) {
        WaitAtPoll gate;
        QueuedBehindToken q(
            with_bytes ? "bcd" : "", 2, {},
            [&](TcpSocketsOptions& options) { gate.install(options); });
        need(::shutdown(q.pair[1], SHUT_WR) == 0, "shutdown");
        // Wait until the socket has polled and observed EOF (`recv == 0`).
        gate.hold(*q.sockets);
        q.sockets->stop();
        gate.release();
        q.sockets->start();
        if (with_bytes) {
            for (const std::size_t given : {3, 4}) {
                q.output.wait_for(given);
                q.output.release_tokens();
            }
            CHECK((q.output.wait_for(6) ==
                   Said{"1 opened", "1 a", "1 bc", "1 d|", "1 std.socket.write", "1 over"}));
        } else {
            CHECK((q.output.wait_for(5) ==
                   Said{"1 opened", "1 a", "1 |", "1 std.socket.write", "1 over"}));
        }
    }
}

// Stopping after the sender claims a final piece with bytes, while `last_piece` and `stopping`
// arrive in the same mailbox batch, must not emit a duplicate `last` on restart (STDSOCKET-9).
void a_stop_after_claiming_last_piece_does_not_repeat_end() {
    Script script;
    int pair[2];
    local_pair(pair);
    script.options.pending_socket = [&] { return pair[0]; };
    std::atomic<int> claims = 0;
    Signal offered, proceed;
    script.options.before_claim = [&] {
        if (++claims == 2) {
            offered.say();
            proceed.wait();
        }
    };
    WaitAtPoll gate;
    gate.install(script.options);
    Holds output;
    ScriptedSockets sockets(script.options, output);
    sockets.start();
    need(::write(pair[1], "a", 1) == 1, "last bytes");
    need(::shutdown(pair[1], SHUT_WR) == 0, "last end");
    TcpCommands start;
    start.connect.push_back({{}, {"127.0.0.1", 80}});
    start.receive.push_back(1);
    sockets.send(std::move(start));
    CHECK(offered.within(5s));
    // Hold the worker before poll, let the sender claim `1 a|` (queuing `last_piece`),
    // then stop before releasing the worker so both arrive in one mailbox batch.
    gate.hold(sockets);
    proceed.say();
    CHECK((output.wait_for(2) == Said{"1 opened", "1 a|"}));
    sockets.stop();
    gate.release();
    sockets.start();
    CHECK((output.wait_for(4) == Said{"1 opened", "1 a|", "1 std.socket.write", "1 over"}));
    ::close(pair[1]);
}

// An unclaimed bare end replayed after a restart survives a second restart even though the
// stream already ended and was erased from `streams_`, including with a post-stop send (STDSOCKET-9).
void a_second_restart_keeps_an_unclaimed_empty_end() {
    for (const bool sends : {false, true}) {
        WaitAtPoll gate;
        std::atomic<bool> trap = false;
        Signal offered, proceed;
        QueuedBehindToken q(
            "", 262'144, {},
            [&](TcpSocketsOptions& options) {
                gate.install(options);
                options.before_claim = [&] {
                    if (trap.exchange(false)) {
                        offered.say();
                        proceed.wait();
                    }
                };
            });
        need(::shutdown(q.pair[1], SHUT_WR) == 0, "shutdown");
        gate.hold(*q.sockets);
        q.sockets->stop();
        gate.release();
        // Hold the sender before claiming the replayed empty `last` and stop a second time.
        trap = true;
        q.sockets->start();
        CHECK(offered.within(5s));
        q.sockets->stop();
        if (sends) {
            TcpCommands post;
            post.send.push_back({1, data_of("x"), false});
            q.sockets->send(std::move(post));
        }
        proceed.say();
        q.sockets->start();
        CHECK((q.output.wait_for(5) == Said{"1 opened", "1 a", "1 |", "1 std.socket.write", "1 over"}));
    }
}

// An active subscriber keeps an unclaimed bare end across stop even if it sends while stopped
// without leaving the subscription (STDSOCKET-9).
void an_unclaimed_empty_end_survives_stop_and_send() {
    Script script;
    int pair[2];
    local_pair(pair);
    script.options.pending_socket = [&] { return pair[0]; };
    std::atomic<int> claims = 0;
    Signal offered, proceed;
    script.options.before_claim = [&] {
        if (++claims == 2) {
            offered.say();
            proceed.wait();
        }
    };
    Holds output;
    ScriptedSockets sockets(script.options, output);
    sockets.start();
    need(::shutdown(pair[1], SHUT_WR) == 0, "empty end");
    TcpCommands start;
    start.connect.push_back({{}, {"127.0.0.1", 80}});
    start.receive.push_back(1);
    sockets.send(std::move(start));
    CHECK(offered.within(5s));
    sockets.stop();
    TcpCommands post;
    post.send.push_back({1, data_of("x"), false});
    sockets.send(std::move(post));
    proceed.say();
    sockets.start();
    CHECK((output.wait_for(4) == Said{"1 opened", "1 |", "1 std.socket.write", "1 over"}));
    ::close(pair[1]);
}

// Repeated commands after `stop` fold per stream rather than queuing unbounded records.
void commands_after_stop_fold_per_stream() {
    QueuedBehindToken q("b");
    TcpCommands pause;
    pause.pause.push_back(1);
    q.sockets->send(std::move(pause));
    q.sockets->stop();
    Repeated::Counts counts;
    for (int i = 0; i < 500; ++i) {
        TcpCommands c;
        c.send.push_back({1, TcpData::share(Repeated{16, counts}), false});
        c.pause.push_back(1);
        q.sockets->send(std::move(c));
        TcpCommands r;
        r.resume.push_back(1);
        q.sockets->send(std::move(r));
    }
    CHECK(counts.probes == 0 && counts.ranges == 0 && counts.views == 0);
    q.sockets->start();
    q.output.wait_for(3);
    q.output.release_tokens();
    CHECK((q.output.wait_for(5) == Said{"1 opened", "1 a", "1 b", "1 std.socket.read", "1 over"}));
}

// A normal last piece with bytes also holds the stream's place while paused, even if the socket
// releases and ends the connection before the piece's token is let go (STDSOCKET-28).
void an_orderly_end_counts_while_paused_piece_waits() {
    Script script;
    int pairs[2][2];
    for (auto& pair : pairs) local_pair(pair);
    int next_pair = 0;
    script.options.pending_socket = [&] { return pairs[next_pair++][0]; };
    script.options.max_connections = 1;
    {
        Program program(script.options);
        program.says_taken = false;
        program.start();
        program.connect({"127.0.0.1", 80});
        program.wait_there(1);
        program.send(1, "", true);
        char byte = 0;
        CHECK(::recv(pairs[0][1], &byte, 1, 0) == 0);
        program.say(&TcpCommands::pause, 1);
        program.settle();
        need(::write(pairs[0][1], "a", 1) == 1, "last bytes");
        need(::shutdown(pairs[0][1], SHUT_WR) == 0, "last end");
        program.hold(true);
        program.say(&TcpCommands::resume, 1);
        // Claiming the last piece releases and ends the stream while `give` is still blocked.
        program.wait_place(TcpPlace::released, 1);
        program.settle();
        program.say(&TcpCommands::pause, 1);
        program.settle();
        program.hold(false);
        program.wait_over(1);
        CHECK((program.said(1) == Said{"opened", "ok a", "end", "over"}));
        program.connect({"127.0.0.1", 80});
        program.wait_over(2);
        CHECK((program.said(2) == Said{"opened", "err std.socket.connect", "over"}));
        program.say(&TcpCommands::taken, 1);
        program.settle();
        program.connect({"127.0.0.1", 80});
        program.wait_there(3);
        need(::write(pairs[1][1], "b", 1) == 1, "next stream");
        program.wait_bytes(3, 1);
        CHECK((program.said(3) == Said{"opened", "ok b"}));
    }
    for (auto& pair : pairs) ::close(pair[1]);
}

// Buffered bytes read before a failure are kept across restart even when the stream's `opened`
// has not yet been claimed by the sender (STDSOCKET-12/29).
void a_restart_keeps_bytes_before_an_unclaimed_open() {
    Peer peer;
    peer.listen();
    Signal released;
    TcpSocketsOptions options;
    options.on_place = [&](TcpPlace place) {
        if (place.kind == TcpPlace::released && place.number == 2) released.say();
    };
    Holds output;
    output.hold(1);
    ScriptedSockets sockets(options, output);
    sockets.start();
    TcpCommands first;
    first.connect.push_back({{}, {"127.0.0.1", 0}});
    sockets.send(std::move(first));
    output.wait_for(1);  // sender is blocked inside `give` for stream 1's `opened`
    TcpCommands second;
    second.connect.push_back({{}, peer.address()});
    sockets.send(std::move(second));
    const auto far = peer.accept();
    CHECK(far->send("bc"));
    far->reset();
    CHECK(released.within(5s));
    sockets.stop();
    output.hold(0);
    sockets.start();
    // Stream 2's opening is replayed; once subscribed, its buffered bytes precede the error.
    output.wait_for(4);  // 1 opened, 2 opened, 1 std.socket.connect, 1 over
    TcpCommands receive;
    receive.receive.push_back(2);
    sockets.send(std::move(receive));
    output.wait_for(5);
    output.release_tokens();
    const Said all = output.wait_for(7);
    CHECK((all == Said{"1 opened", "2 opened", "1 std.socket.connect", "1 over",
                       "2 bc", "2 std.socket.read", "2 over"}));
}

// After a stop no more is given than the call that is under way, and the next start tells the
// rest of what the start before it had to tell.
void a_stop_while_something_is_given() {
    Peer taken;  // nothing can listen there
    taken.listen();
    Holds output;
    TcpSocketsOptions options;
    options.connect_timeout = 1h;
    options.search = [](const std::string&) { return TcpFound{{}, "nowhere"}; };
    ScriptedSockets sockets(options, output);
    // The program is told of the first of three.
    output.hold(1);
    sockets.start();
    TcpCommands said;
    for (int each = 0; each < 3; ++each) said.connect.push_back({{}, {"127.0.0.1", 0}});
    sockets.send(std::move(said));
    output.wait_for(1);
    sockets.stop();
    output.hold(3);
    // The openings of the others are told next, and no failure before the next stop (STDSOCKET-7).
    sockets.start();
    said = {};
    said.attempt = 51;
    said.listen.push_back(taken.address());
    output.wait_for(3);
    sockets.stop();
    // Each is told why it was refused, and a listener that fails comes behind them.
    output.hold(11);
    sockets.start();
    sockets.send(std::move(said));
    CHECK((output.wait_for(11) == Said{"1 opened", "2 opened", "3 opened",
                                       "1 std.socket.connect", "1 over",
                                       "2 std.socket.connect", "2 over",
                                       "3 std.socket.connect", "3 over",
                                       "4 std.socket.listen not listening attempt 51", "4 over"}));
    sockets.stop();
    output.hold(0);
}

// The same where the stop comes between a stream's failure and its end, and before a listener
// is told of: neither comes twice, and neither is lost.
void a_stop_while_a_start_tells_of_the_one_before() {
    Holds output;
    Signal listening;
    TcpSocketsOptions options;
    options.on_place = [&](TcpPlace place) {
        if (place.kind == TcpPlace::listening) listening.say();
    };
    Peer peer;
    peer.listen();
    ScriptedSockets sockets(options, output);
    sockets.start();
    TcpCommands said;
    said.connect.push_back({{}, peer.address()});
    said.attempt = 52;
    said.listen.push_back({"127.0.0.1", 0});
    sockets.send(std::move(said));
    const auto far = peer.accept();
    output.wait_for(1);
    listening.wait();
    output.hold(2);
    sockets.start();
    output.wait_for(2);
    sockets.stop();
    output.hold(0);
    sockets.start();
    const Said all = output.wait_for(5);
    CHECK((all == Said{"1 opened", "1 std.socket.read", "1 over", "3 std.socket.listen not listening attempt 52",
                       "3 over"}));
}

// The same where a stream was closed, and only that was not told: it did not break.
void a_stop_before_an_end_is_told() {
    Peer peer;
    peer.listen();
    Holds output;
    ScriptedSockets sockets({}, output);
    sockets.start();
    TcpCommands said;
    said.connect.push_back({{}, peer.address()});
    sockets.send(std::move(said));
    const auto far = peer.accept();
    output.wait_for(1);
    output.hold(2);
    said = {};
    said.connect.push_back({{}, peer.address()});
    said.close.push_back(1);
    sockets.send(std::move(said));
    output.wait_for(2);
    sockets.stop();
    output.hold(0);
    sockets.start();
    CHECK((output.wait_for(5) == Said{"1 opened", "2 opened", "1 over", "2 std.socket.read", "2 over"}));
}

// What was sent behind the socket's last look is let go once it has stopped, though the socket
// is there still, and a token of it too.
void a_stop_lets_go_of_what_was_sent() {
    Peer peer;
    peer.listen();
    Holds output;
    WaitAtPoll gate;
    TcpSocketsOptions options;
    gate.install(options);
    ScriptedSockets sockets(options, output);
    sockets.start();
    TcpCommands said;
    said.connect.push_back({{}, peer.address()});
    said.receive.push_back(1);
    sockets.send(std::move(said));
    const auto far = peer.accept();
    CHECK(far->send("a"));
    output.wait_for(2);  // it is open, and the piece has the token
    gate.hold(sockets);
    const auto gone = std::make_shared<Signal>();
    Bytes data = bytes_of({some_bytes(MiB)});
    data.owner = std::shared_ptr<const void>(data.owner.get(), [gone, held = data.owner](const void*) mutable {
        held.reset();
        gone->say();
    });
    const std::weak_ptr<const void> owner = data.owner;
    said = {};
    said.send.push_back({1, TcpData::share(data), false});
    data = {};
    sockets.send(std::move(said));
    said = {};
    sockets.stop();
    CHECK(!owner.expired());
    Repeated::Counts counts;
    TcpCommands stopped;
    stopped.send.push_back({1, TcpData::share(Repeated{13, counts}), false});
    sockets.send(std::move(stopped));
    CHECK(counts.probes == 0 && counts.ranges == 0 && counts.views == 0);
    gate.release();
    gone->wait();
    CHECK(owner.expired());
}

// A search that waits for a thread must not begin after a stop, even while
// the sender is held in `give`. It could hold up the next start.
void a_stop_while_a_search_waits() {
    const auto go = std::make_shared<Signal>();
    const auto begun = std::make_shared<Signal>();
    const auto gone = std::make_shared<Signal>();
    std::mutex mutex;
    Said hosts;
    Holds output;
    Script script;
    auto& options = script.options;
    options.max_searches = 1;
    options.search = [&, go, begun, gone](const std::string& host) {
        Leaves::on_this_thread(gone);
        {
            const std::lock_guard lock(mutex);
            hosts.push_back(host);
        }
        begun->say();
        if (host == "slow") go->wait();
        return TcpFound{{}, "nowhere"};
    };
    ScriptedSockets sockets(options, output);
    sockets.start();
    TcpCommands said;
    said.connect.push_back({{}, {"slow", 80}});
    sockets.send(std::move(said));
    begun->wait();
    output.wait_for(1);
    output.hold(2);
    said = {};
    said.connect.push_back({{}, {"waits", 80}});
    sockets.send(std::move(said));
    output.wait_for(2);
    sockets.stop();
    go->say();
    gone->wait();  // it has looked for another
    {
        const std::lock_guard lock(mutex);
        CHECK((hosts == Said{"slow"}));
    }
    output.hold(0);
}

// The same for one that the socket would only ask for after the stop, in a cycle that is under
// way then: the next start's own search is the first.
void a_search_that_comes_after_a_stop() {
    Signal listening;
    Signal stopped;
    std::mutex mutex;
    Said hosts;
    Holds output;
    TcpSocketsOptions options;
    options.max_searches = 1;
    options.search = [&](const std::string& host) {
        const std::lock_guard lock(mutex);
        hosts.push_back(host);
        return TcpFound{{}, "nowhere"};
    };
    options.on_place = [&](TcpPlace place) {
        if (place.kind != TcpPlace::listening) return;
        listening.say();
        stopped.wait();
    };
    ScriptedSockets sockets(options, output);
    sockets.start();
    TcpCommands said;
    said.attempt = 53;
    said.listen.push_back({"127.0.0.1", 0});
    said.listen.push_back({"late", 80});
    sockets.send(std::move(said));
    listening.wait();
    sockets.stop();
    stopped.say();
    sockets.start();
    // Both listeners of before are told as failed, each with its end.
    for (const auto& line : output.wait_for(4)) CHECK(has(line, " over") || has(line, " attempt 53"));
    said = {};
    said.attempt = 54;
    said.listen.push_back({"next", 80});
    sockets.send(std::move(said));
    const Said all = output.wait_for(6);
    CHECK(all.size() == 6 && has(all[4], " attempt 54"));
    const std::lock_guard lock(mutex);
    CHECK((hosts == Said{"next"}));
}

// A start that is over before the socket has looked once tells nothing, and forgets nothing:
// the next one tells what was open before it.
void starts_that_follow_at_once() {
    for (int turn = 0; turn < 40; ++turn) {
        Program program;
        program.start();
        program.listen();
        auto fars = come_in(program, 1);
        program.settle();
        program.start();
        if (turn % 2 == 0) program.stop();
        program.start();
        program.wait_over(1);
        // The number that a start gave the failed listener is not used again, where it was
        // stopped before it told of that.
        std::int64_t failed = 0;
        program.until([&] {
            for (const std::int64_t number : {2, 3}) {
                if (program.of(number).over) failed = number;
            }
            return failed != 0;
        });
        CHECK((program.said(1) == Said{"accepted", "err std.socket.read", "over"}));
        CHECK((program.said(failed) == Said{"not listening", "err std.socket.listen", "over"}));
    }
}

// Tokens that outlive the socket.
class Keeps final : public TcpSocketsOutput {
public:
    bool may_wait() const override { return false; }
    void give(TcpNews&& news) override {
        const std::lock_guard lock(mutex_);
        if (news.piece) got_ = true;
        kept_.push_back(std::move(news));
        changed_.notify_all();
    }
    void log(const std::string&) override {}
    void wait_for_a_piece() {
        std::unique_lock lock(mutex_);
        changed_.wait(lock, [this] { return got_; });
    }
    void let_go() {
        const std::lock_guard lock(mutex_);
        kept_.clear();
    }

private:
    std::mutex mutex_;
    std::condition_variable changed_;
    bool got_ = false;
    std::vector<TcpNews> kept_;
};

// STDSOCKET-5. The first turn writes "ab". In the next one, start a cycle
// between two sendmsg calls. Only "d" still waits, below the two-byte limit.
void a_cycle_between_writes() {
    Peer peer;
    peer.listen();
    Signal preparing;
    Signal resume;
    TcpSocketsOptions options;
    options.turn_bytes = 2;
    options.write_blocks = 1;
    options.pressure_low_mark = 0;
    options.pressure_high_mark = options.max_unsent = 2;
    Keeps output;
    ScriptedSockets sockets(options, output);
    sockets.start();
    TcpCommands first;
    first.connect.push_back({{}, peer.address()});
    first.send.push_back({1, data_of("abc"), false});
    TcpData last{1, [&](std::size_t, std::size_t) {
        preparing.say();
        resume.wait();
        return TcpBlocks{{"d"}, {}};
    }};
    first.send.push_back({1, std::move(last), false});
    sockets.send(std::move(first));
    const auto far = peer.accept();
    preparing.wait();
    output.let_go();  // pressure has arrived
    TcpCommands next;
    next.send.push_back({1, data_of("e"), true});
    sockets.send(std::move(next));
    resume.say();
    CHECK(far->read_to_end() == "abcde");
}

void a_token_that_outlives_the_socket() {
    Peer peer;
    peer.listen();
    Keeps output;
    ScriptedSockets sockets({}, output);
    sockets.start();
    TcpCommands said;
    said.connect.push_back({{}, peer.address()});
    said.receive.push_back(1);  // the first number: a cycle connects before it receives
    sockets.send(std::move(said));
    CHECK(peer.accept()->send("a"));
    output.wait_for_a_piece();
}

// The last bytes of a stream that broke are taken, and the next cycle connects. There is room
// for that, also where the socket hears of both at once (STDSOCKET-28).
void a_connection_behind_the_last_bytes_of_one_that_broke() {
    Peer peer;
    peer.listen();
    Signal waits;
    Signal go;
    TcpSocketsOptions options;
    options.max_connections = 1;
    options.on_place = [&, broke = false](TcpPlace place) mutable {
        if (place.kind == TcpPlace::released) broke = true;
        if (place.kind != TcpPlace::waiting || !broke) return;
        waits.say();
        go.wait();
    };
    Keeps output;
    ScriptedSockets sockets(options, output);
    sockets.start();
    TcpCommands said;
    said.connect.push_back({{}, peer.address()});
    said.receive.push_back(1);
    sockets.send(std::move(said));
    const auto far = peer.accept();
    CHECK(far->send("a"));
    output.wait_for_a_piece();
    far->reset();
    waits.wait();
    output.let_go();
    said = {};
    said.connect.push_back({{}, peer.address()});
    sockets.send(std::move(said));
    go.say();
    peer.accept();
}

// An output that answers from inside `give`, on the socket's own thread, as is allowed.
class Answers final : public TcpSocketsOutput {
public:
    bool may_wait() const override { return false; }
    void give(TcpNews&& news) override {
        TcpCommands said;
        if (news.accepted) said.receive.push_back(news.stream);
        const bool listens = news.accepted || news.not_listening;
        CHECK(news.attempt == (listens ? std::optional<std::int64_t>(attempt) : std::nullopt));
        if (news.not_listening) {
            said.attempt = ++attempt;
            said.listen.push_back(*news.not_listening);
        }
        echo(news, said);
        sockets->send(std::move(said));
    }
    void log(const std::string&) override {}
    TcpSockets* sockets = nullptr;
    std::atomic<std::int64_t> attempt = 1;  // of the last `listen`
};
void an_answer_from_inside_give() {
    Signal listening;
    std::int64_t port = 0;
    TcpSocketsOptions options;
    options.on_place = [&](TcpPlace place) {
        if (place.kind != TcpPlace::listening) return;
        port = place.number;
        listening.say();
    };
    Answers output;
    ScriptedSockets sockets(options, output);
    output.sockets = &sockets;
    sockets.start();
    TcpCommands said;
    said.attempt = output.attempt;
    said.listen.push_back({"127.0.0.1", 0});
    sockets.send(std::move(said));
    listening.wait();
    const auto far = far_to(port);
    far->reads();
    far->sends(8 * MiB);
    CHECK(far->has_all(8 * MiB));
}

// The same through starts in the middle of it, and an end there. What each start tells of the
// one before is given at once, and the answer to it is not lost: it listens again.
void answers_from_inside_give_while_it_starts_again() {
    std::mutex mutex;
    std::condition_variable changed;
    std::deque<std::int64_t> ports;
    TcpSocketsOptions options;
    options.on_place = [&](TcpPlace place) {
        if (place.kind != TcpPlace::listening) return;
        const std::lock_guard lock(mutex);
        ports.push_back(place.number);
        changed.notify_all();
    };
    std::unique_ptr<Far> far;  // it goes on while the socket ends
    Answers output;
    ScriptedSockets sockets(options, output);
    output.sockets = &sockets;
    sockets.start();
    TcpCommands said;
    said.attempt = output.attempt;
    said.listen.push_back({"127.0.0.1", 0});
    sockets.send(std::move(said));
    for (int turn = 0; turn < 20; ++turn) {
        std::int64_t port = 0;
        {
            std::unique_lock lock(mutex);
            changed.wait(lock, [&] { return !ports.empty(); });
            port = ports.front();
            ports.pop_front();
        }
        far = far_to(port);
        far->sends(64 * MiB);
        CHECK(far->read(64 * KiB) == some_bytes(64 * KiB));
        far->reads(false);
        if (turn < 19) sockets.start();
    }
}

// Lets go of all that comes.
class Drops final : public TcpSocketsOutput {
public:
    bool may_wait() const override { return false; }
    void give(TcpNews&& news) override {
        const std::lock_guard lock(mutex_);
        if (news.piece) got_ = true;
        changed_.notify_all();
    }
    void log(const std::string&) override {}
    void wait_for_a_piece() {
        std::unique_lock lock(mutex_);
        changed_.wait(lock, [this] { return got_; });
        got_ = false;
    }

private:
    std::mutex mutex_;
    std::condition_variable changed_;
    bool got_ = false;
};

// A start while bytes come, and while they are written: also with no `stop` before it.
void starts_in_the_middle() {
    Peer peer;
    peer.listen();
    Drops output;
    ScriptedSockets sockets({}, output);
    for (std::int64_t turn = 1; turn <= 20; ++turn) {
        sockets.start();
        TcpCommands said;
        said.connect.push_back({{}, peer.address()});
        said.receive.push_back(turn);  // no number comes again
        said.send.push_back({turn, data_of(some_bytes(8 * MiB)), false});
        sockets.send(std::move(said));
        const auto far = peer.accept();
        far->sends(64 * MiB);
        output.wait_for_a_piece();
        if (turn % 2 == 0) sockets.stop();
        if (turn % 3 != 0) sockets.start();
    }
}

void a_socket_that_never_starts() {
    Program program;
    program.send(1, "a");
    program.connect({"127.0.0.1", 1});
    program.stop();
}

// A stop waits for no network: not while it connects, reads or writes, nor while the
// program takes nothing.
void stops_in_the_middle() {
    Peer silent;
    const bool is_silent = silent.never_answers();
    for (int kind = 0; kind < 4; ++kind) {
        if (kind == 0 && !is_silent) continue;
        Program program({}, [](TcpNews&, TcpCommands&) {});
        program.max_pending = kind == 3 ? 1 : 0;
        program.start();
        program.listen();
        auto fars = come_in(program, 1);
        if (kind == 0) {
            program.connect(silent.address());
            program.wait_place(TcpPlace::asked, 2);
        }
        if (kind == 1) program.settle();
        if (kind == 2) {
            program.send(1, some_bytes(20 * MiB));
            program.wait_place(TcpPlace::full, 1);
        }
        if (kind == 3) {
            program.hold(true);
            fars[0]->sends(16 * MiB);
        }
        if (kind != 3) {
            program.stop();
            program.send(1, "a");
            program.stop();
        }
    }
}

// Sends of another thread go on while the socket is stopped and started.
void many_connections_that_come_and_go() {
    TcpSocketsOptions options;
    options.max_connections = 10;
    Program program(options, echo);
    program.start();
    program.listen();
    const auto port = program.port();
    std::vector<std::thread> callers;
    std::atomic<int> right{0};
    for (int caller = 0; caller < 8; ++caller) {
        callers.emplace_back([&, caller] {
            for (int call = 0; call < 25; ++call) {
                const auto far = far_to(port);
                const std::string bytes = "caller " + std::to_string(caller) + " call " + std::to_string(call);
                if (!far->send(bytes)) continue;
                far->end();
                if (far->read_to_end() == bytes) ++right;
            }
        });
    }
    for (auto& each : callers) each.join();
    CHECK(right == 200);
    program.wait_over(200);
}

// ---- Options ----

void options_that_do_not_fit() {
    const auto refused = [](auto change) {
        TcpSocketsOptions options;
        change(options);
        return TcpSockets::refusal(options).has_value();
    };
    CHECK(!refused([](auto&) {}));
    CHECK(!refused([](auto& o) { o.pressure_low_mark = 0; }));
    CHECK(refused([](auto& o) { o.pressure_low_mark = -1; }));
    CHECK(refused([](auto& o) { o.pressure_low_mark = o.pressure_high_mark; }));
    CHECK(!refused([](auto& o) { o.pressure_low_mark = o.pressure_high_mark - 1; }));
    CHECK(!refused([](auto& o) { o.pressure_high_mark = o.max_unsent; }));
    CHECK(refused([](auto& o) { o.pressure_high_mark = o.max_unsent + 1; }));
    CHECK(!refused([](auto& o) { o.max_queued_bytes = 1; }));
    CHECK(refused([](auto& o) { o.max_queued_bytes = 0; }));
    CHECK(!refused([](auto& o) { o.max_connections = 1; }));
    CHECK(refused([](auto& o) { o.max_connections = 0; }));
    // With none of these nothing would ever be done.
    for (const auto size : {&TcpSocketsOptions::max_piece, &TcpSocketsOptions::plain_buffer,
                            &TcpSocketsOptions::turn_bytes, &TcpSocketsOptions::write_blocks,
                            &TcpSocketsOptions::max_searches, &TcpSocketsOptions::break_events}) {
        CHECK(!refused([&](auto& o) { o.*size = 1; }));
        CHECK(refused([&](auto& o) { o.*size = 0; }));
    }
    // It does not start with any of them.
    TcpSocketsOptions options;
    options.write_blocks = 0;
    Drops output;
    ScriptedSockets sockets(options, output);
    bool started = true;
    try {
        sockets.start();
    } catch (const std::invalid_argument&) {
        started = false;
    }
    CHECK(!started);
    // One that is only not above zero fails each connection, and no start (STDSOCKET-7, -16).
    CHECK(!refused([](auto& o) { o.connect_timeout = 0s; }));
    CHECK(!refused([](auto& o) { o.keep_alive = 0s; }));
}

// The smallest that fit.
void the_smallest_options() {
    TcpSocketsOptions options;
    options.max_queued_bytes = 1;
    options.pressure_low_mark = 0;
    options.pressure_high_mark = 1;
    options.max_unsent = 1;
    options.max_piece = 1;
    options.plain_buffer = 1;
    options.turn_bytes = 1;
    options.write_blocks = 1;
    options.max_searches = 1;
    options.break_events = 1;
    Program program(options, echo);
    program.start();
    program.listen();
    auto fars = come_in(program, 1);
    fars[0]->reads();
    fars[0]->sends(10 * KiB);
    CHECK(fars[0]->has_all(10 * KiB));
    program.wait_over(1);
    CHECK(!program.told(1).failed);
}

struct Test {
    const char* name;
    void (*run)();
};

#define TEST(name) {#name, name}
const Test units[] = {
    TEST(distinct_numbers_across_bindings),
    TEST(a_wide_byte_count),
    TEST(a_long_cycle),
    TEST(data_beside_refusals),
    TEST(a_piece_before_claim),
    TEST(a_stop_before_claim),
    TEST(a_restart_keeps_every_reply),
    TEST(a_restart_keeps_a_failure_behind_a_piece),
    TEST(a_restart_keeps_the_bytes_before_a_failure),
    TEST(a_restart_drops_what_nobody_takes),
    TEST(a_restart_keeps_an_observed_end_before_failure),
    TEST(a_stop_after_claiming_last_piece_does_not_repeat_end),
    TEST(a_second_restart_keeps_an_unclaimed_empty_end),
    TEST(an_unclaimed_empty_end_survives_stop_and_send),
    TEST(commands_after_stop_fold_per_stream),
    TEST(an_orderly_end_counts_while_paused_piece_waits),
    TEST(unlisten_before_offer),
    TEST(connections_that_are_refused),
    TEST(a_search_deadline),
    TEST(unanswered_addresses),
    TEST(no_blocks_for_rejected_or_dropped_sends),
    TEST(the_marks),
    TEST(a_stop_while_a_search_waits),
    TEST(a_socket_that_never_starts),
    TEST(options_that_do_not_fit),
};

const Test live[] = {
    TEST(a_listener_beside_pending_news),
    TEST(a_stream_that_the_program_opens),
    TEST(a_stream_that_comes_in),
    TEST(bytes_sent_before_the_connection),
    TEST(every_byte_both_ways),
    TEST(empty_bytes_and_two_ends),
    TEST(bytes_after_the_end),
    TEST(many_blocks_and_two_callers),
    TEST(nothing_comes_before_it_is_received),
    TEST(a_closed_port),
    TEST(options_at_their_ends),
    TEST(a_search_that_takes_too_long),
    TEST(more_searches_than_threads),
    TEST(searches_that_nobody_waits_for),
    TEST(an_address_that_never_answers),
    TEST(an_address_that_refuses),
    TEST(the_time_runs_out_before_the_socket_looks),
    TEST(a_connection_that_breaks_before_the_socket_looks),
    TEST(addresses_that_cannot_be_listened_at),
    TEST(a_port_that_becomes_free),
#ifdef __linux__
    TEST(a_batch_of_listeners),
#endif
    TEST(an_address_that_is_listened_at_no_longer),
    TEST(a_name_that_is_listened_at),
    TEST(a_name_with_an_address_that_is_refused),
    TEST(a_listener_that_goes_during_the_search),
    TEST(as_many_connections_as_may_be),
    TEST(many_that_are_refused),
    TEST(room_for_one_of_two),
    TEST(no_keep_alive_for_one_that_comes_in),
    TEST(a_relay_whose_far_side_reads_late),
    TEST(a_relay_whose_sides_both_read_late),
    TEST(a_relay_both_ways_and_one_side_sends_first),
    TEST(a_relay_both_ways),
    TEST(a_relay_whose_sides_both_send_first),
    TEST(a_relay_that_heeds_no_pressure),
    TEST(a_relay_whose_far_side_never_reads),
    TEST(a_relay_that_makes_ten_times_as_much),
    TEST(a_relay_that_answers_a_cycle_later),
    TEST(three_streams_into_one),
    TEST(a_crowd_of_40_into_one),
    TEST(a_crowd_of_200_into_one),
    TEST(three_streams_into_one_and_none_is_paused),
    TEST(one_stream_to_40_paused_for_all),
    TEST(one_stream_to_40_and_one_is_not_heeded),
    TEST(echoes_beside_one_that_never_reads),
    TEST(answers_that_pause_what_asks),
    TEST(answers_that_pause_nothing),
    TEST(an_echo_beside_pressure_that_comes_and_goes),
    TEST(a_publisher_that_leaves_values_out),
    TEST(a_publisher_that_ignores_the_pressure),
    TEST(bounded_send_blocks),
    TEST(values_longer_than_the_limit),
    TEST(a_value_behind_one_longer_than_the_limit),
    TEST(pressure_in_one_write),
    TEST(bytes_sent_with_the_connection),
    TEST(a_program_that_takes_long),
    TEST(buffers_of_other_sizes),
    TEST(no_piece_while_a_true_is_on_its_way),
    TEST(a_paused_stream),
    TEST(no_more_is_read_than_may_be),
    TEST(a_program_with_little_room),
    TEST(a_far_side_that_breaks_while_it_is_behind),
    TEST(a_near_side_that_breaks_while_it_is_paused),
    TEST(a_side_that_ends_while_it_is_paused),
    TEST(a_side_that_ends_and_then_breaks_while_it_is_paused),
    TEST(a_side_that_breaks_after_its_end_was_given),
#ifdef __linux__
    TEST(a_side_that_breaks_after_both_have_ended),
#endif
    TEST(a_side_that_breaks_after_this_one_has_ended),
    TEST(a_stream_that_breaks_and_nobody_receives_it),
    TEST(a_stream_that_breaks_before_it_is_used),
    TEST(a_stream_that_breaks_counts_while_its_bytes_wait),
    TEST(a_stream_that_breaks_counts_while_a_piece_is_out),
    TEST(a_stream_counts_while_the_service_keeps_a_piece),
    TEST(a_place_that_is_free_with_the_connect),
    TEST(a_restart_keeps_a_paused_claim_whose_token_is_out),
    TEST(a_restart_keeps_bytes_before_an_unclaimed_open),
    TEST(a_write_after_the_other_side_has_gone),
    TEST(bytes_before_a_failure),
    TEST(more_bytes_before_a_failure_than_may_be_read),
    TEST(a_stream_that_is_closed),
    TEST(a_stream_that_finishes),
    TEST(a_side_that_does_not_end),
    TEST(a_side_that_does_not_end_after_an_early_end),
    TEST(a_stream_that_finishes_before_it_is_up),
    TEST(a_side_that_takes_nothing),
    TEST(a_side_that_takes_little_at_a_time),
    TEST(nothing_moves),
    TEST(a_token_let_go_after_the_next_start),
    TEST(a_stop_closes_everything),
    TEST(a_start_after_an_end_was_given),
    TEST(a_stop_while_something_is_given),
    TEST(a_stop_while_a_start_tells_of_the_one_before),
    TEST(a_stop_before_an_end_is_told),
    TEST(a_stop_lets_go_of_what_was_sent),
    TEST(a_search_that_comes_after_a_stop),
    TEST(starts_that_follow_at_once),
    TEST(a_cycle_between_writes),
    TEST(a_token_that_outlives_the_socket),
    TEST(a_connection_behind_the_last_bytes_of_one_that_broke),
    TEST(an_answer_from_inside_give),
    TEST(answers_from_inside_give_while_it_starts_again),
    TEST(starts_in_the_middle),
    TEST(stops_in_the_middle),
    TEST(many_connections_that_come_and_go),
    TEST(the_smallest_options),
};

// A test that waits for what never comes: its name, and the end.
void hangs(int) {
    const char* said[] = {__FILE__, ":0: ", now_running, ": failed: it waits for ever\n"};
    for (const char* each : said) {
        if (::write(STDERR_FILENO, each, std::strlen(each)) < 0) break;
    }
    ::_exit(1);
}

// The largest crowd needs about 410 open files at a time, and macOS gives a process 256.
void allow_open_files() {
    constexpr rlim_t wanted = 4'096;
    rlimit files{};
    need(::getrlimit(RLIMIT_NOFILE, &files) == 0, "tcp_sockets: getrlimit");
    if (files.rlim_cur != RLIM_INFINITY && files.rlim_cur < wanted) {
        files.rlim_cur = files.rlim_max == RLIM_INFINITY ? wanted : std::min(wanted, files.rlim_max);
        need(::setrlimit(RLIMIT_NOFILE, &files) == 0, "tcp_sockets: setrlimit");
    }
}

}  // namespace

int main(int count, char** names) {
    const bool peers = count == 2 && std::strcmp(names[1], "--live") == 0;
    const auto named = [&](const Test& test) {
        return std::any_of(names + 1, names + count, [&](const char* name) {
            return std::strcmp(name, test.name) == 0;
        });
    };
    int ran = 0;
    for (const auto& test : units) {
        if (count > 1 && !named(test)) continue;
        now_running = test.name;
        test.run();
        ++ran;
    }
    if (peers || std::any_of(std::begin(live), std::end(live), named)) {
        allow_open_files();
        std::signal(SIGALRM, hangs);
        for (const auto& test : live) {
            if (!peers && !named(test)) continue;
            now_running = test.name;
            ::alarm(120);
            test.run();
            ++ran;
        }
    }
    if (failures != 0 || ran == 0) {
        std::fprintf(stderr, "tcp_sockets: %d checks failed in %d tests\n", failures.load(), ran);
        return 1;
    }
    std::printf("tcp_sockets: all checks passed in %d tests\n", ran);
    return 0;
}
