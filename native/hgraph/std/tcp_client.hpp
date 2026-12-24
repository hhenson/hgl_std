// A TCP client that receives and sends bytes: what stands behind std.socket's native
// adaptor `tcp_client` (hgl_std#68). The rules STDSOCKET-1 to STDSOCKET-14 and
// STDSOCKET-16 are those of the page spec/socket.md.
// Written by hand: no module is called std.tcp_client, so `hgl prepare` writes no header
// of this name. It uses no header of hgraph, so its tests need only a compiler;
// socket.cpp joins it to the connector.
#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace hgl_std {

enum class TcpStatus { connecting, connected, not_connected };

struct TcpFailure {
    std::string code;  // one of STDSOCKET-12's four
    std::string message;
};

// Where the client is, for its tests. The thread that gives one goes on when the call
// returns.
enum class TcpEvent {
    resolving,   // the addresses of `host` are looked for next. On a thread of its own,
                 // which can outlive the client: the hook must not name what may be gone
    connecting,  // an address is tried next. On the reading thread
    asked,       // the address is asked, and its answer is waited for next. On the reading
                 // thread, and not where the answer is there at once
    connected,   // on the reading thread
    read,        // every byte that has arrived is read. On the reading thread
    written,     // all that was taken from the queue is with the system. On the writing thread
    closed,      // the connection is released. On the reading thread
    sending,     // a `send` has changed the state, holds the wakes of the run that it
                 // changed, and wakes that run's threads next. On the thread that called it
};

struct TcpClientOptions {
    std::string host;
    std::int64_t port = 0;
    std::chrono::microseconds connect_timeout = std::chrono::seconds(30);
    std::optional<std::chrono::microseconds> keep_alive = std::chrono::seconds(15);  // none: off
    std::size_t max_unsent = 8'388'608;  // in bytes

    // For tests alone.
    std::function<void(TcpEvent)> on_event;
};

// What the client gives, all of it on its reading thread. A call may call `send`.
class TcpClientOutput {
public:
    virtual ~TcpClientOutput() = default;
    // The next bytes, at least one, divided anywhere (STDSOCKET-1). Waits until there is
    // room for them (STDSOCKET-2), or until the output is closed.
    virtual void received(std::string&& bytes) = 0;
    // The other side has ended (STDSOCKET-9). No bytes follow; a failure can.
    virtual void end() = 0;
    // The client has ended (STDSOCKET-12). Nothing follows, a status included.
    virtual void failed(const TcpFailure& failure) = 0;
    virtual void status(TcpStatus status) = 0;
};

class TcpClient {
public:
    // Opens nothing and starts no thread. `output` outlives the client.
    TcpClient(TcpClientOptions options, TcpClientOutput& output);
    // Stops, and waits for the reading and the writing thread, neither of which waits for
    // the network then. The output must not hold `received` back by then.
    ~TcpClient();

    TcpClient(const TcpClient&) = delete;
    TcpClient& operator=(const TcpClient&) = delete;

    // `start`, `send` and `stop` never wait for the network.

    // Connects, on threads of its own. It may be called again once the client has failed
    // or has been stopped: the threads before it are on their way out.
    void start();

    // Puts the bytes in the queue, each piece after the one before it and nothing between
    // them, and after them ends this side where `shutdown` is set. An empty piece is
    // nothing (STDSOCKET-3). Safe from any thread, also while another calls `start`: the
    // bytes are then dropped with the run before, or belong to the new one. A failure found
    // here is given by the reading thread. After a failure or a stop it does nothing.
    void send(std::vector<std::string> pieces, bool shutdown);

    // The client gives nothing more, but for a call already under way, and releases the
    // connection. Bytes not yet written are lost (STDSOCKET-11).
    void stop();

private:
    struct Run;
    std::unique_ptr<Run> run_;
};

}  // namespace hgl_std
