// Tests of hgl_std::TcpClient (hgl_std#68, hgl_std#90): its ten scripted checks and the
// rules STDSOCKET-1 to STDSOCKET-13 of its page spec/socket.md.
//
// TCP may cut or join what is sent anywhere, so a test joins what arrives before it
// compares. Where it needs two pieces, it sends the second once the first was given.
//
// The other side is the test itself, on a port of the loopback address that the system
// picks. The client tells a test where it is, and what it gives says the rest. Nothing here
// sleeps, and no check depends on how long a thing takes, but for the two tests that have
// the time to connect run out: they sleep for that time, and in one of them the client must
// ask within it.
//
// Build and run from the repository's top, with a C++20 compiler and nothing else:
//   g++ -std=c++20 -I native/hgraph native/hgraph/std/tcp_client.cpp
//       tests/native/hgraph/std/tcp_client_test.cpp -o tcp_client_test && ./tcp_client_test
#include "std/tcp_client.hpp"

#include <atomic>
#include <cerrno>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

using hgl_std::TcpClient;
using hgl_std::TcpClientOptions;
using hgl_std::TcpClientOutput;
using hgl_std::TcpEvent;
using hgl_std::TcpFailure;
using hgl_std::TcpStatus;
using namespace std::string_literals;

namespace {

int failures = 0;

#define CHECK(condition)                                                          \
    do {                                                                          \
        if (!(condition)) {                                                       \
            std::fprintf(stderr, "%s:%d: %s: failed: %s\n", __FILE__, __LINE__,   \
                         __func__, #condition);                                   \
            ++failures;                                                           \
        }                                                                         \
    } while (false)

// A call of the system that the test cannot go on without.
void need(bool done, const char* what) {
    if (done) return;
    std::perror(what);
    std::exit(1);
}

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

private:
    std::mutex mutex_;
    std::condition_variable changed_;
    bool said_ = false;
};

// How often the client came to one place.
class Count {
public:
    explicit Count(TcpEvent counted) : counted_(counted) {}

    void operator()(TcpEvent event) {
        if (event != counted_) return;
        const std::lock_guard lock(mutex_);
        ++count_;
        changed_.notify_all();
    }
    void wait_for(int count) {
        std::unique_lock lock(mutex_);
        changed_.wait(lock, [&] { return count_ >= count; });
    }

private:
    const TcpEvent counted_;
    std::mutex mutex_;
    std::condition_variable changed_;
    int count_ = 0;
};

using Given = std::vector<std::string>;

// Everything the client gives, in order, as text: `ok a`, `end`, `err CODE`, and a status
// in brackets. Bytes that follow bytes join them in one `ok`, wherever the pieces end.
class Trace : public TcpClientOutput {
public:
    void received(std::string&& bytes) override {
        {
            const std::lock_guard lock(mutex_);
            if (!in_bytes_) given_.push_back("ok ");
            in_bytes_ = true;
            given_.back() += bytes;
            size_ += bytes.size();
            pieces_.push_back(bytes);
            changed_.notify_all();
        }
        if (on_received) on_received(bytes);
    }
    void end() override { add("end"); }
    void failed(const TcpFailure& failure) override {
        const std::lock_guard lock(mutex_);
        in_bytes_ = false;
        given_.push_back("err " + failure.code);
        message_ = failure.message;
        failed_ = true;
        changed_.notify_all();
    }
    void status(TcpStatus status) override {
        add(status == TcpStatus::connecting  ? "[connecting]"
            : status == TcpStatus::connected ? "[connected]"
                                             : "[not_connected]");
    }

    void wait_for(std::size_t count) {
        std::unique_lock lock(mutex_);
        changed_.wait(lock, [&] { return given_.size() >= count; });
    }
    void wait_for_bytes(std::size_t size) {
        std::unique_lock lock(mutex_);
        changed_.wait(lock, [&] { return size_ >= size; });
    }
    void wait_for_the_failure() {
        std::unique_lock lock(mutex_);
        changed_.wait(lock, [this] { return failed_; });
    }
    Given given() {
        const std::lock_guard lock(mutex_);
        return given_;
    }
    // The bytes as they were given, piece by piece.
    std::vector<std::string> pieces() {
        const std::lock_guard lock(mutex_);
        return pieces_;
    }
    std::string message() {
        const std::lock_guard lock(mutex_);
        return message_;
    }
    bool has_failed() {
        const std::lock_guard lock(mutex_);
        return failed_;
    }

    std::function<void(const std::string&)> on_received;  // set before the client starts

private:
    void add(std::string what) {
        const std::lock_guard lock(mutex_);
        in_bytes_ = false;
        given_.push_back(std::move(what));
        changed_.notify_all();
    }

    std::mutex mutex_;
    std::condition_variable changed_;
    Given given_;
    std::vector<std::string> pieces_;
    std::size_t size_ = 0;   // of all pieces
    bool in_bytes_ = false;  // the last of `given_` is an `ok`
    std::string message_;
    bool failed_ = false;
};

// The other side of one connection.
class Connection {
public:
    explicit Connection(int socket) : socket_(socket) {
        const int on = 1;
        need(::setsockopt(socket_, IPPROTO_TCP, TCP_NODELAY, &on, sizeof on) == 0, "TCP_NODELAY");
    }
    Connection(Connection&& other) noexcept : socket_(std::exchange(other.socket_, -1)) {}
    ~Connection() {
        if (socket_ >= 0) ::close(socket_);
    }

    void send(std::string_view bytes) {
        while (!bytes.empty()) {
            const auto count = ::send(socket_, bytes.data(), bytes.size(), 0);
            need(count > 0, "tcp_client: send");
            bytes.remove_prefix(static_cast<std::size_t>(count));
        }
    }
    void end() { need(::shutdown(socket_, SHUT_WR) == 0, "tcp_client: shutdown"); }

    // The next `size` bytes, or fewer where the client ends or breaks the connection.
    std::string read(std::size_t size) {
        std::string bytes(size, '\0');
        std::size_t at = 0;
        while (at < size) {
            const auto count = ::recv(socket_, bytes.data() + at, size - at, 0);
            if (count < 0 && errno == EINTR) continue;
            if (count <= 0) break;
            at += static_cast<std::size_t>(count);
        }
        bytes.resize(at);
        return bytes;
    }
    std::string read_to_end() {
        std::string bytes;
        for (;;) {
            const std::string next = read(65'536);
            if (next.empty()) return bytes;
            bytes += next;
        }
    }

    // Breaks the connection: the client is sent a reset, and no end.
    void reset() {
        const linger none{1, 0};
        need(::setsockopt(socket_, SOL_SOCKET, SO_LINGER, &none, sizeof none) == 0, "SO_LINGER");
        ::close(std::exchange(socket_, -1));
    }

private:
    int socket_;
};

// A port of the loopback address. While it does not listen, a connection is refused, and
// no other program can take the port.
class Peer {
public:
    Peer() : socket_(::socket(AF_INET, SOCK_STREAM, 0)) {
        need(socket_ >= 0, "tcp_client: socket");
        address_.sin_family = AF_INET;
        address_.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        need(::bind(socket_, get(), sizeof address_) == 0, "tcp_client: bind");
        socklen_t length = sizeof address_;
        need(::getsockname(socket_, get(), &length) == 0, "tcp_client: getsockname");
    }
    ~Peer() { ::close(socket_); }
    Peer(const Peer&) = delete;
    Peer& operator=(const Peer&) = delete;

    void listen(int waiting = 8) { need(::listen(socket_, waiting) == 0, "tcp_client: listen"); }
    int port() const { return ntohs(address_.sin_port); }

    Connection accept() {
        const int socket = ::accept(socket_, nullptr, nullptr);
        need(socket >= 0, "tcp_client: accept");
        return Connection(socket);
    }

    // Whether a connection comes to be accepted within the time.
    bool is_asked(std::chrono::milliseconds time) const {
        pollfd waiting{socket_, POLLIN, 0};
        return ::poll(&waiting, 1, static_cast<int>(time.count())) == 1;
    }

    // Fills a queue of one, so that the next connection is not answered.
    int fill() {
        const int socket = ::socket(AF_INET, SOCK_STREAM, 0);
        need(socket >= 0 && ::connect(socket, get(), sizeof address_) == 0, "tcp_client: connect");
        pollfd waiting{socket_, POLLIN, 0};
        need(::poll(&waiting, 1, -1) == 1, "tcp_client: poll");
        return socket;
    }

private:
    sockaddr* get() { return reinterpret_cast<sockaddr*>(&address_); }

    int socket_;
    sockaddr_in address_{};
};

// `size` bytes with every value among them. A part of them that is lost, or moved by less
// than 65,536 bytes, shows.
std::string some_bytes(std::size_t size) {
    std::string bytes(size, '\0');
    for (std::size_t at = 0; at < size; ++at) {
        bytes[at] = static_cast<char>(static_cast<unsigned char>((at + at / 256) % 256));
    }
    return bytes;
}

TcpClientOptions to(const Peer& peer) {
    TcpClientOptions options;
    options.host = "127.0.0.1";
    options.port = peer.port();
    return options;
}

// Has the search for the address wait for the test. The thread that searches may outlive
// the client, so it shares the signal.
std::shared_ptr<Signal> hold_the_search(TcpClientOptions& options) {
    auto go = std::make_shared<Signal>();
    options.on_event = [go](TcpEvent event) {
        if (event == TcpEvent::resolving) go->wait();
    };
    return go;
}

void checks_1_and_2_read_to_the_end_and_send_after_it() {
    Peer peer;
    peer.listen();
    Trace trace;
    {
        TcpClient client(to(peer), trace);
        client.start();
        Connection other = peer.accept();
        other.send("a\r\n\nb");
        other.end();
        trace.wait_for(4);
        CHECK((trace.given() == Given{"[connecting]", "[connected]", "ok a\r\n\nb", "end"}));

        client.send({"late"}, false);
        CHECK(other.read(4) == "late");
        // Both sides have ended.
        client.send({}, true);
        CHECK(other.read_to_end().empty());
        trace.wait_for(5);
    }
    CHECK(trace.given().size() == 5);
    CHECK(trace.given().back() == "[not_connected]");
}

void check_3_shut_down_and_read_the_answer() {
    Peer peer;
    peer.listen();
    Trace trace;
    {
        TcpClient client(to(peer), trace);
        client.start();
        client.send({"x"}, false);
        client.send({"y"}, true);
        Connection other = peer.accept();
        CHECK(other.read_to_end() == "xy");
        other.send("answer");
        other.end();
        trace.wait_for(5);
        // The shutdown said again is nothing new.
        client.send({}, true);
    }
    CHECK((trace.given() ==
           Given{"[connecting]", "[connected]", "ok answer", "end", "[not_connected]"}));
}

void check_4_answer_each_piece() {
    Peer peer;
    peer.listen();
    Trace trace;
    TcpClient* running = nullptr;
    trace.on_received = [&](const std::string& bytes) { running->send({bytes}, false); };
    std::string sent;
    for (int at = 0; at < 1'000; ++at) sent += std::to_string(at) + "\n";
    {
        TcpClient client(to(peer), trace);
        running = &client;
        client.start();
        Connection other = peer.accept();
        other.send(sent);
        CHECK(other.read(sent.size()) == sent);
        other.end();
        trace.wait_for(4);
    }
    CHECK((trace.given() == Given{"[connecting]", "[connected]", "ok " + sent, "end"}));
}

// Every byte value goes both ways unchanged. More waits than one read takes, and no piece
// is longer than that (STDSOCKET-2).
void every_byte_both_ways_in_pieces_of_a_limit() {
    Peer peer;
    peer.listen();
    TcpClientOptions options = to(peer);
    Signal sent;
    options.on_event = [&](TcpEvent event) {
        if (event == TcpEvent::connected) sent.wait();
    };
    const std::string bytes = some_bytes(30'000);
    Trace trace;
    {
        TcpClient client(options, trace);
        client.start();
        Connection other = peer.accept();
        other.send(bytes);
        other.end();
        sent.say();
        trace.wait_for(4);
        client.send({bytes}, true);
        CHECK(other.read_to_end() == bytes);
    }
    CHECK(trace.given()[2] == "ok " + bytes);
    for (const auto& piece : trace.pieces()) CHECK(!piece.empty() && piece.size() <= 8'192);
}

void check_5_bytes_before_the_connection() {
    Peer peer;
    peer.listen();
    TcpClientOptions options = to(peer);
    const auto go = hold_the_search(options);
    Trace trace;
    TcpClient client(options, trace);
    client.start();
    client.send({"early", "\xE2\x82\xAC"}, false);
    go->say();
    Connection other = peer.accept();
    CHECK(other.read(8) == "early\xE2\x82\xAC");
}

struct Failed {
    Given given;
    std::string message;
};

// Runs the client until it fails.
Failed fail(const TcpClientOptions& options) {
    Trace trace;
    {
        TcpClient client(options, trace);
        client.start();
        trace.wait_for_the_failure();
    }
    return {trace.given(), trace.message()};
}

void check_6_no_connection() {
    const Given at_once{"err std.socket.connect"};
    const Given tried{"[connecting]", "err std.socket.connect"};
    Peer peer;  // it does not listen

    const Failed refused = fail(to(peer));
    CHECK(refused.given == tried);
    CHECK(refused.message.starts_with("cannot connect to 127.0.0.1 port " +
                                      std::to_string(peer.port()) + ": "));

    TcpClientOptions options = to(peer);
    options.host = "no-such-host.invalid";
    CHECK(fail(options).given == tried);
    options.host = "";
    CHECK(fail(options).given == at_once);

    // From here a connection would be accepted.
    peer.listen();
    options.host = "127.0.0.1\0x"s;
    CHECK(fail(options).given == at_once);
    for (const std::int64_t port : {0, -1, 65'536}) {
        options = to(peer);
        options.port = port;
        CHECK(fail(options).given == at_once);
    }
    for (const int time : {0, -1}) {
        options = to(peer);
        options.connect_timeout = std::chrono::seconds(time);
        CHECK(fail(options).given == at_once);
        options = to(peer);
        options.keep_alive = std::chrono::seconds(time);
        CHECK(fail(options).given == at_once);
    }
}

// The search for the address has no end of its own.
void the_search_takes_too_long() {
    Peer peer;
    peer.listen();
    TcpClientOptions options = to(peer);
    options.connect_timeout = std::chrono::milliseconds(1);
    const auto go = hold_the_search(options);
    CHECK((fail(options).given == Given{"[connecting]", "err std.socket.connect"}));
    go->say();
}

void nothing_answers() {
#ifdef __linux__
    // Linux gives no answer while the queue of a port is full.
    Peer peer;
    peer.listen(0);
    const int first = peer.fill();
    TcpClientOptions options = to(peer);
    options.connect_timeout = std::chrono::milliseconds(50);
    CHECK((fail(options).given == Given{"[connecting]", "err std.socket.connect"}));
    ::close(first);
#endif
}

void check_7_a_reset() {
    Peer peer;
    peer.listen();
    Trace trace;
    {
        TcpClient client(to(peer), trace);
        client.start();
        Connection other = peer.accept();
        other.send("a\nunfinished");
        trace.wait_for_bytes(12);
        other.reset();
        trace.wait_for(4);
        client.send({"dropped"}, true);
    }
    CHECK((trace.given() ==
           Given{"[connecting]", "[connected]", "ok a\nunfinished", "err std.socket.read"}));
}

// The writing thread may be the one that is told of the reset. The reading thread must
// not take what it then sees for the other side's end, and gives the bytes before it.
void a_reset_that_a_write_meets() {
#ifdef __linux__
    // Other systems drop the bytes that a reset finds unread.
    Peer peer;
    peer.listen();
    Trace trace;
    Signal go;
    trace.on_received = [&](const std::string& bytes) {
        if (bytes == "a") go.wait();
    };
    {
        TcpClient client(to(peer), trace);
        client.start();
        Connection other = peer.accept();
        other.send("a");
        trace.wait_for_bytes(1);
        other.send("b");
        other.reset();
        client.send({"x"}, false);
        go.say();
        trace.wait_for_the_failure();
    }
    const Given given = trace.given();
    CHECK(given.size() == 4);
    CHECK(given[2] == "ok ab");
    CHECK(given.back() == "err std.socket.read" || given.back() == "err std.socket.write");
#endif
}

// A connection that is made and broken before the client looks was made all the same: no
// other address is tried, and the bytes that arrived are given.
void a_reset_before_the_client_looks() {
#ifdef __linux__
    // Other systems drop the bytes that a reset finds unread.
    Peer peer;
    peer.listen();
    TcpClientOptions options = to(peer);
    Signal broken;
    options.on_event = [&](TcpEvent event) {
        if (event == TcpEvent::asked) broken.wait();
    };
    Trace trace;
    {
        TcpClient client(options, trace);
        client.start();
        Connection other = peer.accept();
        other.send("ab");
        other.reset();
        broken.say();
        trace.wait_for_the_failure();
    }
    CHECK((trace.given() ==
           Given{"[connecting]", "[connected]", "ok ab", "err std.socket.read"}));
#endif
}

// A send fails when the connection is made and the client has yet to see it: the bytes that
// arrived come before the failure (STDSOCKET-12).
void a_failed_send_before_the_client_looks() {
    Peer peer;
    peer.listen();
    TcpClientOptions options = to(peer);
    options.max_unsent = 4;
    Signal go;
    options.on_event = [&](TcpEvent event) {
        if (event == TcpEvent::asked) go.wait();
    };
    Trace trace;
    {
        TcpClient client(options, trace);
        client.start();
        Connection other = peer.accept();
        other.send("greeting");
        client.send({"abcde"}, false);
        go.say();
        trace.wait_for_the_failure();
    }
    CHECK((trace.given() == Given{"[connecting]", "[connected]", "ok greeting",
                                  "err std.socket.unsent_limit"}));
}

// A send that fails before the address is asked: no connection is made for its sake.
void a_failed_send_before_the_address_is_asked() {
    Peer peer;
    peer.listen();
    TcpClientOptions options = to(peer);
    options.max_unsent = 4;
    TcpClient* running = nullptr;
    options.on_event = [&](TcpEvent event) {
        if (event == TcpEvent::connecting) running->send({"abcde"}, false);
    };
    Trace trace;
    {
        TcpClient client(options, trace);
        running = &client;
        client.start();
        trace.wait_for(2);
    }
    CHECK((trace.given() == Given{"[connecting]", "err std.socket.unsent_limit"}));
}

// A connection made in time is taken, also where the client looks after the time
// (STDSOCKET-7). The other side acts in the hook, once the client has asked. Where it has
// not acted, no bytes are waited for, and the check fails.
void the_time_runs_out_before_the_client_looks() {
    Peer peer;
    peer.listen();
    TcpClientOptions options = to(peer);
    const auto time = std::chrono::seconds(2);
    options.connect_timeout = time;
    std::optional<Connection> other;
    options.on_event = [&](TcpEvent event) {
        if (event != TcpEvent::asked || !peer.is_asked(std::chrono::seconds(10))) return;
        other.emplace(peer.accept());
        other->send("greeting");
        other->end();
        std::this_thread::sleep_for(time);
    };
    Trace trace;
    {
        TcpClient client(options, trace);
        client.start();
        // A failure to connect would be the second and last thing given. The hook has run
        // by then, if it runs at all: not where the connection is made at once.
        trace.wait_for(2);
        if (other && !trace.has_failed()) trace.wait_for(4);
    }
    CHECK(other.has_value());
    CHECK((trace.given() == Given{"[connecting]", "[connected]", "ok greeting", "end"}));
}

// After the time no address is asked, also one that would answer at once (STDSOCKET-7).
void the_time_runs_out_before_the_address_is_asked() {
    Peer peer;
    peer.listen();
    TcpClientOptions options = to(peer);
    const auto time = std::chrono::milliseconds(200);
    options.connect_timeout = time;
    options.on_event = [&, time](TcpEvent event) {
        if (event == TcpEvent::connecting) std::this_thread::sleep_for(time);
    };
    Trace trace;
    {
        TcpClient client(options, trace);
        client.start();
        trace.wait_for(2);
    }
    CHECK((trace.given() == Given{"[connecting]", "err std.socket.connect"}));
}

void check_8_too_many_bytes_wait() {
    Peer peer;
    peer.listen();
    TcpClientOptions options = to(peer);
    options.max_unsent = 1'000'000;
    {
        Trace trace;
        {
            TcpClient client(options, trace);
            client.start();
            const Connection other = peer.accept();  // it reads nothing
            trace.wait_for(2);
            while (!trace.has_failed()) client.send({std::string(1'000'000, 'x')}, false);
        }
        CHECK((trace.given() ==
               Given{"[connecting]", "[connected]", "err std.socket.unsent_limit"}));
        CHECK(trace.message().starts_with("more than 1000000 bytes wait"));
    }
    // Before there is a connection too. As many as the limit are not too many.
    options.max_unsent = 4;
    const auto go = hold_the_search(options);
    Trace trace;
    {
        TcpClient client(options, trace);
        client.start();
        client.send({"ab", "cd"}, false);
        client.send({}, false);
        client.send({"e"}, false);
        trace.wait_for(2);
    }
    CHECK((trace.given() == Given{"[connecting]", "err std.socket.unsent_limit"}));
    go->say();
}

// One value alone can be too large, with nothing before it in the queue.
void a_value_larger_than_the_limit() {
    Peer peer;
    peer.listen();
    TcpClientOptions options = to(peer);
    options.max_unsent = 4;
    {
        Trace trace;
        {
            TcpClient client(options, trace);
            client.start();
            Connection other = peer.accept();
            client.send({"abcd"}, true);
            CHECK(other.read_to_end() == "abcd");
        }
        CHECK(!trace.has_failed());
    }
    Trace trace;
    {
        TcpClient client(options, trace);
        client.start();
        Connection other = peer.accept();
        trace.wait_for(2);
        client.send({"abcde"}, false);
        CHECK(other.read_to_end().empty());
        trace.wait_for_the_failure();
    }
    CHECK((trace.given() ==
           Given{"[connecting]", "[connected]", "err std.socket.unsent_limit"}));
    CHECK(trace.message().starts_with("more than 4 bytes wait"));
}

// Empty bytes are nothing: not in the queue, and no failure after the shutdown.
void empty_bytes_do_nothing() {
    Peer peer;
    peer.listen();
    Trace trace;
    {
        TcpClient client(to(peer), trace);
        client.start();
        Connection other = peer.accept();
        client.send({""}, false);
        client.send({"", "a", "", "b", ""}, false);
        client.send({""}, true);
        client.send({""}, false);
        client.send({"", ""}, true);
        CHECK(other.read_to_end() == "ab");
        other.end();
        trace.wait_for(4);
    }
    CHECK((trace.given() == Given{"[connecting]", "[connected]", "end", "[not_connected]"}));
}

// What one call sends is written whole, with nothing of another call inside it
// (STDSOCKET-4).
void two_calls_are_not_mixed() {
    constexpr std::size_t calls = 200;
    constexpr std::size_t size = 1'000;  // of each call
    const std::string one = std::string(size - 1, 'a') + "A";
    const std::string two = std::string(size - 1, 'b') + "B";
    Peer peer;
    peer.listen();
    Trace trace;
    std::string received;
    {
        TcpClient client(to(peer), trace);
        client.start();
        Connection other = peer.accept();
        const auto send = [&client](const std::string& whole) {
            for (std::size_t call = 0; call < calls; ++call) {
                client.send({whole.substr(0, size - 1), whole.substr(size - 1)}, false);
            }
        };
        std::thread first([&] { send(one); });
        std::thread second([&] { send(two); });
        received = other.read(2 * calls * size);
        first.join();
        second.join();
    }
    std::size_t ones = 0;
    std::size_t twos = 0;
    for (std::size_t at = 0; at < received.size(); at += size) {
        const auto call = std::string_view(received).substr(at, size);
        ones += call == one ? 1 : 0;
        twos += call == two ? 1 : 0;
    }
    CHECK(ones == calls);
    CHECK(twos == calls);
}

// Written bytes wait no longer.
void written_bytes_make_room() {
    Peer peer;
    peer.listen();
    TcpClientOptions options = to(peer);
    options.max_unsent = 1;
    Count written(TcpEvent::written);
    options.on_event = [&](TcpEvent event) {
        // This event can come after the client is gone, so it touches nothing.
        if (event != TcpEvent::resolving) written(event);
    };
    Trace trace;
    {
        TcpClient client(options, trace);
        client.start();
        Connection other = peer.accept();
        for (int at = 1; at <= 10; ++at) {
            client.send({"x"}, false);
            written.wait_for(at);
        }
        client.send({}, true);
        CHECK(other.read_to_end() == std::string(10, 'x'));
    }
    CHECK(!trace.has_failed());
}

// An output with room for one piece, which the test takes out one at a time. A piece that
// finds no room waits, as the connector's `send_blocking` does, until there is room or the
// output is closed.
class OnePiece : public TcpClientOutput {
public:
    void received(std::string&& bytes) override {
        std::unique_lock lock(mutex_);
        if (held_) {
            waiting_ = true;
            changed_.notify_all();
        }
        changed_.wait(lock, [this] { return closed_ || !held_; });
        waiting_ = false;
        if (closed_) return;
        held_ = true;
        bytes_ = std::move(bytes);
        changed_.notify_all();
    }
    void end() override { received("(end)"); }
    void failed(const TcpFailure& failure) override { received("(" + failure.code + ")"); }
    void status(TcpStatus) override {}

    std::string take() {
        std::unique_lock lock(mutex_);
        changed_.wait(lock, [this] { return held_; });
        held_ = false;
        changed_.notify_all();
        return bytes_;
    }
    void wait_until_a_piece_waits() {
        std::unique_lock lock(mutex_);
        changed_.wait(lock, [this] { return waiting_; });
    }
    void close() {
        const std::lock_guard lock(mutex_);
        closed_ = true;
        changed_.notify_all();
    }

private:
    std::mutex mutex_;
    std::condition_variable changed_;
    std::string bytes_;
    bool held_ = false;
    bool waiting_ = false;
    bool closed_ = false;
};

void check_9_a_full_output_drops_no_byte_and_stops_no_write() {
    Peer peer;
    peer.listen();
    OnePiece output;
    TcpClient client(to(peer), output);
    client.start();
    Connection other = peer.accept();
    const std::string bytes = some_bytes(30'000);  // of several pieces
    other.send(bytes);
    other.end();
    output.wait_until_a_piece_waits();
    client.send({"out"}, false);
    CHECK(other.read(3) == "out");
    std::string taken;
    while (taken.size() < bytes.size()) taken += output.take();
    CHECK(taken == bytes);
    CHECK(output.take() == "(end)");
}

// Bytes are given as they come: the client waits for no more of a character.
void check_10_a_character_in_two_pieces() {
    Peer peer;
    peer.listen();
    Trace trace;
    {
        TcpClient client(to(peer), trace);
        client.start();
        Connection other = peer.accept();
        other.send("a\xE2\x82");
        trace.wait_for_bytes(3);
        other.send("\xAC");
        trace.wait_for_bytes(4);
        client.stop();  // `other` closes before the client goes, which would give an end
    }
    CHECK((trace.given() == Given{"[connecting]", "[connected]", "ok a\xE2\x82\xAC"}));
    CHECK(trace.pieces().back() == "\xAC");
}

void bytes_after_the_shutdown() {
    Peer peer;
    peer.listen();
    {
        Trace trace;
        {
            TcpClient client(to(peer), trace);
            client.start();
            trace.wait_for(2);
            client.send({}, true);
            client.send({"x"}, false);
            trace.wait_for(3);
            client.send({"y"}, false);
        }
        CHECK((trace.given() == Given{"[connecting]", "[connected]", "err std.socket.write"}));
    }
    // Also once both sides have ended.
    Peer another;
    another.listen();
    Trace trace;
    {
        TcpClient client(to(another), trace);
        client.start();
        client.send({}, true);
        Connection other = another.accept();
        other.end();
        trace.wait_for(4);
        client.send({"x"}, false);
        trace.wait_for(5);
    }
    CHECK((trace.given() == Given{"[connecting]", "[connected]", "end", "[not_connected]",
                                  "err std.socket.write"}));
}

void a_client_that_never_starts() {
    Peer peer;
    Trace trace;
    { TcpClient client(to(peer), trace); }
    {
        TcpClient client(to(peer), trace);
        client.send({"x"}, true);
        client.stop();
    }
    CHECK(trace.given().empty());
}

// The end of the client waits for no search.
void a_stop_during_the_search() {
    Peer peer;
    peer.listen();
    TcpClientOptions options = to(peer);
    const auto go = hold_the_search(options);
    Trace trace;
    {
        TcpClient client(options, trace);
        client.start();
        trace.wait_for(1);
        client.stop();
    }
    CHECK((trace.given() == Given{"[connecting]"}));
    go->say();
}

void a_stop_while_it_connects() {
    Peer peer;
    peer.listen();
    TcpClientOptions options = to(peer);
    TcpClient* running = nullptr;
    Signal stopped;
    options.on_event = [&](TcpEvent event) {
        if (event != TcpEvent::connecting) return;
        running->stop();
        stopped.say();
    };
    Trace trace;
    {
        TcpClient client(options, trace);
        running = &client;
        client.start();
        stopped.wait();
    }
    CHECK((trace.given() == Given{"[connecting]"}));
}

void a_stop_while_it_waits_for_bytes() {
    Peer peer;
    peer.listen();
    Trace trace;
    TcpClient client(to(peer), trace);
    client.start();
    Connection other = peer.accept();
    trace.wait_for(2);
    client.stop();
    CHECK(other.read_to_end().empty());  // the connection is released
    client.send({"x"}, false);
    client.stop();
    CHECK((trace.given() == Given{"[connecting]", "[connected]"}));
}

void a_stop_while_a_piece_waits() {
    Peer peer;
    peer.listen();
    OnePiece output;
    const std::string bytes = some_bytes(30'000);  // of several pieces
    {
        TcpClient client(to(peer), output);
        client.start();
        Connection other = peer.accept();
        other.send(bytes);
        output.wait_until_a_piece_waits();
        client.stop();
        output.close();
    }
    CHECK(bytes.starts_with(output.take()));
}

// Bytes not yet written are lost, and nothing waits for them (STDSOCKET-11).
void a_stop_while_it_writes() {
    Peer peer;
    peer.listen();
    constexpr std::size_t size = 64'000'000;  // more than the system holds
    TcpClientOptions options = to(peer);
    options.max_unsent = size;
    Trace trace;
    std::size_t received = 0;
    {
        TcpClient client(options, trace);
        client.start();
        Connection other = peer.accept();
        trace.wait_for(2);
        client.send({std::string(size, 'x')}, false);
        CHECK(other.read(1) == "x");
        client.stop();
        received = other.read_to_end().size();
    }
    CHECK(received < size);
    CHECK((trace.given() == Given{"[connecting]", "[connected]"}));
}

void a_stop_after_the_end() {
    Peer peer;
    peer.listen();
    Trace trace;
    {
        TcpClient client(to(peer), trace);
        client.start();
        peer.accept().end();
        trace.wait_for(3);
    }
    CHECK((trace.given() == Given{"[connecting]", "[connected]", "end"}));
}

// A reset starts the same client again after its failure, with nothing of the run before.
void a_failed_client_starts_again() {
    Peer peer;
    Trace trace;
    {
        TcpClient client(to(peer), trace);
        client.start();
        client.send({"lost"}, true);
        trace.wait_for(2);
        client.stop();
        peer.listen();
        client.start();
        Connection other = peer.accept();
        client.send({"x"}, true);
        CHECK(other.read_to_end() == "x");
        other.send("a");
        other.end();
        trace.wait_for(7);
    }
    CHECK((trace.given() == Given{"[connecting]", "err std.socket.connect", "[connecting]",
                                  "[connected]", "ok a", "end", "[not_connected]"}));
}

// The pipes that this program has open. A test opens few descriptors, and the system gives
// the lowest that is free.
std::set<std::pair<dev_t, ino_t>> open_pipes() {
    std::set<std::pair<dev_t, ino_t>> pipes;
    for (int descriptor = 0; descriptor < 1'024; ++descriptor) {
        struct stat found {};
        if (::fstat(descriptor, &found) == 0 && S_ISFIFO(found.st_mode)) {
            pipes.emplace(found.st_dev, found.st_ino);
        }
    }
    return pipes;
}

// How many files `open_pipes` counts for one pipe: the two ends are one file on Linux and
// two on macOS.
std::size_t files_of_a_pipe() {
    int ends[2];
    CHECK(::pipe(ends) == 0);
    struct stat read {};
    struct stat write {};
    CHECK(::fstat(ends[0], &read) == 0);
    CHECK(::fstat(ends[1], &write) == 0);
    ::close(ends[0]);
    ::close(ends[1]);
    return read.st_dev == write.st_dev && read.st_ino == write.st_ino ? 1 : 2;
}

// A send of another thread has let go of the lock and has yet to wake the client, which
// starts again meanwhile (hgl_std#78). A wake is a pipe, closed when the wake is freed: so
// long as the send is under way, both pipes of the run it was made in stay open.
void a_start_during_a_send() {
    Peer peer;
    peer.listen();
    Trace trace;
    Signal sending;
    Signal go;
    std::atomic<bool> first = true;
    {
        TcpClientOptions options = to(peer);
        options.on_event = [&](TcpEvent event) {
            if (event != TcpEvent::sending || !first.exchange(false)) return;
            sending.say();
            go.wait();
        };
        TcpClient client(options, trace);
        const auto others = open_pipes();
        client.start();
        Connection before = peer.accept();
        trace.wait_for(2);
        auto wakes = open_pipes();
        for (const auto& other : others) wakes.erase(other);
        CHECK(wakes.size() == 2 * files_of_a_pipe());
        std::thread sender([&] { client.send({"old"}, false); });
        sending.wait();
        client.stop();
        client.start();
        Connection other = peer.accept();
        const auto still_open = open_pipes();
        for (const auto& wake : wakes) CHECK(still_open.contains(wake));
        go.say();
        sender.join();
        client.send({"new"}, true);
        CHECK(other.read_to_end() == "new");
        other.end();
        trace.wait_for(6);
    }
    CHECK((trace.given() == Given{"[connecting]", "[connected]", "[connecting]", "[connected]",
                                  "end", "[not_connected]"}));
}

// The same with no order between the two: each run fails, and the next starts while
// another thread sends without a pause.
void starts_while_another_thread_sends() {
    constexpr std::size_t runs = 200;
    Peer peer;  // refuses each connection
    TcpClientOptions options = to(peer);
    options.max_unsent = 10'000;
    Trace trace;
    {
        TcpClient client(options, trace);
        std::atomic<bool> done = false;
        std::thread sender([&] {
            while (!done) {
                client.send({"x"}, false);
                std::this_thread::yield();
            }
        });
        for (std::size_t run = 1; run <= runs; ++run) {
            client.start();
            trace.wait_for(2 * run);
        }
        done = true;
        sender.join();
    }
    const Given given = trace.given();
    CHECK(given.size() == 2 * runs);
    for (std::size_t at = 0; at + 1 < given.size(); at += 2) {
        CHECK(given[at] == "[connecting]");
        // The other thread may fill the queue before the refusal comes.
        CHECK((given[at + 1] == "err std.socket.connect" ||
               given[at + 1] == "err std.socket.unsent_limit"));
    }
}

}  // namespace

int main() {
    ::alarm(480);  // ends the program where a client hangs, before the step's own time does
    checks_1_and_2_read_to_the_end_and_send_after_it();
    check_3_shut_down_and_read_the_answer();
    check_4_answer_each_piece();
    every_byte_both_ways_in_pieces_of_a_limit();
    check_5_bytes_before_the_connection();
    check_6_no_connection();
    the_search_takes_too_long();
    nothing_answers();
    check_7_a_reset();
    a_reset_that_a_write_meets();
    a_reset_before_the_client_looks();
    a_failed_send_before_the_client_looks();
    a_failed_send_before_the_address_is_asked();
    the_time_runs_out_before_the_client_looks();
    the_time_runs_out_before_the_address_is_asked();
    check_8_too_many_bytes_wait();
    a_value_larger_than_the_limit();
    empty_bytes_do_nothing();
    two_calls_are_not_mixed();
    written_bytes_make_room();
    check_9_a_full_output_drops_no_byte_and_stops_no_write();
    check_10_a_character_in_two_pieces();
    bytes_after_the_shutdown();
    a_client_that_never_starts();
    a_stop_during_the_search();
    a_stop_while_it_connects();
    a_stop_while_it_waits_for_bytes();
    a_stop_while_a_piece_waits();
    a_stop_while_it_writes();
    a_stop_after_the_end();
    a_failed_client_starts_again();
    a_start_during_a_send();
    starts_while_another_thread_sends();
    if (failures != 0) {
        std::fprintf(stderr, "tcp_client: %d checks failed\n", failures);
        return 1;
    }
    std::puts("tcp_client: all checks passed");
    return 0;
}
