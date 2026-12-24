// Tests of hgl_std::TcpClient (hgl_std#68): its ten scripted checks and the rules
// STDSOCKET-1 to STDSOCKET-13 of its page spec/socket.md.
//
// The other side is the test itself, on a port of the loopback address that the system
// picks. Nothing here sleeps, and no check depends on how long a thing takes: the client
// tells a test where it is, and what it gives says the rest.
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
// in brackets.
class Trace : public TcpClientOutput {
public:
    void line(std::string&& text) override {
        add("ok " + text);
        if (on_line) on_line(text);
    }
    void end() override { add("end"); }
    void failed(const TcpFailure& failure) override {
        const std::lock_guard lock(mutex_);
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
    void wait_for_the_failure() {
        std::unique_lock lock(mutex_);
        changed_.wait(lock, [this] { return failed_; });
    }
    Given given() {
        const std::lock_guard lock(mutex_);
        return given_;
    }
    std::string message() {
        const std::lock_guard lock(mutex_);
        return message_;
    }
    bool has_failed() {
        const std::lock_guard lock(mutex_);
        return failed_;
    }

    std::function<void(const std::string&)> on_line;  // set before the client starts

private:
    void add(std::string what) {
        const std::lock_guard lock(mutex_);
        given_.push_back(std::move(what));
        changed_.notify_all();
    }

    std::mutex mutex_;
    std::condition_variable changed_;
    Given given_;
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
        trace.wait_for(6);
        CHECK((trace.given() ==
               Given{"[connecting]", "[connected]", "ok a", "ok ", "ok b", "end"}));

        client.send({"late"}, false);
        CHECK(other.read(5) == "late\n");
        // Both sides have ended.
        client.send({}, true);
        CHECK(other.read_to_end().empty());
        trace.wait_for(7);
    }
    CHECK(trace.given().size() == 7);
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
        CHECK(other.read_to_end() == "x\ny\n");
        other.send("answer\n");
        other.end();
        trace.wait_for(5);
        // The shutdown said again is nothing new.
        client.send({}, true);
    }
    CHECK((trace.given() ==
           Given{"[connecting]", "[connected]", "ok answer", "end", "[not_connected]"}));
}

void check_4_answer_each_line() {
    Peer peer;
    peer.listen();
    Trace trace;
    TcpClient* running = nullptr;
    trace.on_line = [&](const std::string& text) { running->send({"re " + text}, false); };
    std::string sent;
    std::string answers;
    Given wanted{"[connecting]", "[connected]"};
    for (int at = 0; at < 1'000; ++at) {
        sent += std::to_string(at) + "\n";
        answers += "re " + std::to_string(at) + "\n";
        wanted.push_back("ok " + std::to_string(at));
    }
    wanted.push_back("end");
    {
        TcpClient client(to(peer), trace);
        running = &client;
        client.start();
        Connection other = peer.accept();
        other.send(sent);
        CHECK(other.read(answers.size()) == answers);
        other.end();
        trace.wait_for(wanted.size());
    }
    CHECK(trace.given() == wanted);
}

void check_5_a_line_before_the_connection() {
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
    CHECK(other.read(10) == "early\n\xE2\x82\xAC\n");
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
        trace.wait_for(3);
        other.reset();
        trace.wait_for(4);
        client.send({"dropped"}, true);
    }
    CHECK((trace.given() ==
           Given{"[connecting]", "[connected]", "ok a", "err std.socket.read"}));
}

// The writing thread may be the one that is told of the reset. The reading thread must
// not take what it then sees for the other side's end, and gives the lines before it.
void a_reset_that_a_write_meets() {
#ifdef __linux__
    // Other systems drop the lines that a reset finds unread.
    Peer peer;
    peer.listen();
    Trace trace;
    Signal go;
    trace.on_line = [&](const std::string& text) {
        if (text == "a") go.wait();
    };
    {
        TcpClient client(to(peer), trace);
        client.start();
        Connection other = peer.accept();
        other.send("a\n");
        trace.wait_for(3);
        other.send("b\n");
        other.reset();
        client.send({"x"}, false);
        go.say();
        trace.wait_for(5);
    }
    const Given given = trace.given();
    CHECK(given.size() == 5);
    CHECK(given[3] == "ok b");
    CHECK(given[4] == "err std.socket.read" || given[4] == "err std.socket.write");
#endif
}

// A connection that is made and broken before the client looks was made all the same: no
// other address is tried, and the lines that arrived are given.
void a_reset_before_the_client_looks() {
#ifdef __linux__
    // Other systems drop the lines that a reset finds unread.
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
        other.send("a\nb\n");
        other.reset();
        broken.say();
        trace.wait_for_the_failure();
    }
    CHECK((trace.given() ==
           Given{"[connecting]", "[connected]", "ok a", "ok b", "err std.socket.read"}));
#endif
}

void check_8_too_many_lines_wait() {
    Peer peer;
    peer.listen();
    TcpClientOptions options = to(peer);
    options.max_unsent = 2;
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
        CHECK(trace.message().starts_with("more than 2 lines wait"));
    }
    // Before there is a connection too. Two lines are not too many.
    const auto go = hold_the_search(options);
    Trace trace;
    {
        TcpClient client(options, trace);
        client.start();
        client.send({"1", "2"}, false);
        client.send({}, false);
        client.send({"3"}, false);
        trace.wait_for(2);
    }
    CHECK((trace.given() == Given{"[connecting]", "err std.socket.unsent_limit"}));
    go->say();
}

// A written line waits no longer.
void a_written_line_makes_room() {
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
        CHECK(other.read_to_end().size() == 20);
    }
    CHECK(!trace.has_failed());
}

// An output with room for one line, which the test takes out one at a time. A line that
// finds no room waits, as the connector's `send_blocking` does, until it is taken or the
// output is closed.
class OneLine : public TcpClientOutput {
public:
    void line(std::string&& text) override {
        std::unique_lock lock(mutex_);
        if (held_) {
            waiting_ = true;
            changed_.notify_all();
        }
        changed_.wait(lock, [this] { return closed_ || !held_; });
        waiting_ = false;
        if (closed_) return;
        held_ = true;
        text_ = std::move(text);
        changed_.notify_all();
    }
    void end() override { line("(end)"); }
    void failed(const TcpFailure& failure) override { line("(" + failure.code + ")"); }
    void status(TcpStatus) override {}

    std::string take() {
        std::unique_lock lock(mutex_);
        changed_.wait(lock, [this] { return held_; });
        held_ = false;
        changed_.notify_all();
        return text_;
    }
    void wait_until_a_line_waits() {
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
    std::string text_;
    bool held_ = false;
    bool waiting_ = false;
    bool closed_ = false;
};

void check_9_a_full_output_drops_no_line_and_stops_no_write() {
    Peer peer;
    peer.listen();
    OneLine output;
    TcpClient client(to(peer), output);
    client.start();
    Connection other = peer.accept();
    std::string bytes;
    for (int at = 0; at < 1'000; ++at) bytes += std::to_string(at) + "\n";
    other.send(bytes);
    other.end();
    output.wait_until_a_line_waits();
    client.send({"out"}, false);
    CHECK(other.read(4) == "out\n");
    for (int at = 0; at < 1'000; ++at) CHECK(output.take() == std::to_string(at));
    CHECK(output.take() == "(end)");
}

void check_10_a_line_end_and_a_character_in_two_writes() {
    Peer peer;
    peer.listen();
    TcpClientOptions options = to(peer);
    Count read(TcpEvent::read);
    options.on_event = [&](TcpEvent event) {
        if (event != TcpEvent::resolving) read(event);
    };
    Trace trace;
    {
        TcpClient client(options, trace);
        client.start();
        Connection other = peer.accept();
        int reads = 0;
        for (const char* part : {"a", "b\r", "\n\xE2\x82", "\xAC\n"}) {
            read.wait_for(++reads);  // all that was sent before is read
            other.send(part);
        }
        trace.wait_for(4);
        client.stop();  // `other` closes before the client goes, which would give an end
    }
    CHECK((trace.given() ==
           Given{"[connecting]", "[connected]", "ok ab", "ok \xE2\x82\xAC"}));
}

void a_line_after_the_shutdown() {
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

// Sends the bytes to a client with a limit of 4 bytes, and gives what it makes of them.
Failed receive(std::string_view bytes) {
    Peer peer;
    peer.listen();
    TcpClientOptions options = to(peer);
    options.max_line_length = 4;
    Trace trace;
    {
        TcpClient client(options, trace);
        client.start();
        Connection other = peer.accept();
        other.send(bytes);
        trace.wait_for_the_failure();
    }
    return {trace.given(), trace.message()};
}

void a_bad_line() {
    const Failed encoding = receive("a\n\xFF\nb\n");
    CHECK((encoding.given ==
           Given{"[connecting]", "[connected]", "ok a", "err std.socket.encoding"}));
    CHECK(encoding.message.starts_with("line 2 from 127.0.0.1 port "));

    // The client does not wait for the line's end.
    const Failed length = receive("abcd\r\nabcde");
    CHECK((length.given ==
           Given{"[connecting]", "[connected]", "ok abcd", "err std.socket.line_length"}));
    CHECK(length.message.ends_with(" is longer than 4 bytes"));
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

void a_stop_while_it_waits_for_a_line() {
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

void a_stop_while_a_line_waits() {
    Peer peer;
    peer.listen();
    OneLine output;
    {
        TcpClient client(to(peer), output);
        client.start();
        Connection other = peer.accept();
        other.send("a\nb\nc\n");
        output.wait_until_a_line_waits();
        client.stop();
        output.close();
    }
    CHECK(output.take() == "a");
}

// Lines not yet written are lost, and nothing waits for them (STDSOCKET-11).
void a_stop_while_it_writes() {
    Peer peer;
    peer.listen();
    constexpr std::size_t size = 64'000'000;  // more than the system holds
    Trace trace;
    std::size_t received = 0;
    {
        TcpClient client(to(peer), trace);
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
        CHECK(other.read_to_end() == "x\n");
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
        CHECK(wakes.size() == 2);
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
        CHECK(other.read_to_end() == "new\n");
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
    Trace trace;
    {
        TcpClient client(to(peer), trace);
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
    check_4_answer_each_line();
    check_5_a_line_before_the_connection();
    check_6_no_connection();
    the_search_takes_too_long();
    nothing_answers();
    check_7_a_reset();
    a_reset_that_a_write_meets();
    a_reset_before_the_client_looks();
    check_8_too_many_lines_wait();
    a_written_line_makes_room();
    check_9_a_full_output_drops_no_line_and_stops_no_write();
    check_10_a_line_end_and_a_character_in_two_writes();
    a_line_after_the_shutdown();
    a_bad_line();
    a_client_that_never_starts();
    a_stop_during_the_search();
    a_stop_while_it_connects();
    a_stop_while_it_waits_for_a_line();
    a_stop_while_a_line_waits();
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
