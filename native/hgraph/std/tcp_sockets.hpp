// Every TCP connection of a run, those the program opens and those that come in: what
// stands behind std.socket's native adaptor `tcp_sockets` (hgl_std#102). The rules
// STDSOCKET-1 to STDSOCKET-29 are those of the page spec/socket.md.
// Written by hand: no module is called std.tcp_sockets, so `hgl prepare` writes no header
// of this name. It uses no header of hgraph, so its tests need only a compiler; socket.cpp
// joins it to the connector.
#pragma once

#include <chrono>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace hgl_std {

struct TcpAddress {
    std::string host;
    std::int64_t port = 0;

    friend auto operator<=>(const TcpAddress&, const TcpAddress&) = default;
};

struct TcpFailure {
    std::string code;  // one of STDSOCKET-12's
    std::string message;
};

// ---- Bytes ----

// Memory to read into. It goes back to where it is from with its object.
class TcpBuffer {
public:
    virtual ~TcpBuffer() = default;
    virtual char* data() = 0;
    virtual std::size_t capacity() const = 0;  // at least 1
};

// The first `size` bytes of a buffer.
struct TcpBlock {
    std::unique_ptr<TcpBuffer> buffer;
    std::size_t size = 0;
};

// One range to write. Its views stay valid while the range is held.
struct TcpBlocks {
    std::vector<std::string_view> blocks;
    std::shared_ptr<const void> owner;
};

// Only the socket thread asks for blocks, once it can write. Even an accepted value can
// have far more shared blocks than would fit in a vector (STDSOCKET-5).
struct TcpData {
    std::size_t size = 0;
    std::function<TcpBlocks(std::size_t begin, std::size_t end)> range;

    // Bytes is hglrt::bytes in the provider, and a counted source in tests.
    template <class Bytes>
    static TcpData share(const Bytes& bytes) {
        const auto size = bytes.size();
        if (size == 0) return {};
        return {size, [held = std::make_shared<const Bytes>(bytes)](std::size_t begin, std::size_t end) {
            if (const auto block = held->one_block()) {
                return TcpBlocks{{block->substr(begin, end - begin)}, held};
            }
            auto part = begin == 0 && end == held->size()
                            ? held
                            : std::make_shared<const Bytes>(held->slice(begin, end));
            TcpBlocks result;
            part->each_block([&result](std::string_view block) { result.blocks.push_back(block); });
            result.owner = std::move(part);
            return result;
        }};
    }
};

// ---- What the program says ----

struct TcpConnect {
    std::shared_ptr<const void> key;  // the caller's own, given back with `opened`
    TcpAddress to;
};

struct TcpSend {
    std::int64_t stream = 0;
    TcpData data;
    bool last = false;
};

// All of one cycle, done in this order. The numbers of streams that are over do nothing,
// except in `taken` and `resume` (for their place among `max_connections`).
struct TcpCommands {
    std::int64_t attempt = 0;
    // The program has had every piece of these, or will have none. A piece that was given after
    // the `pause` of its stream is kept by who sends these, and keeps its place among
    // `max_connections` until then, or until the `resume` (STDSOCKET-28). Together with
    // `resume`, this still releases the place of a stream that is over.
    std::vector<std::int64_t> taken;
    std::vector<TcpAddress> listen;
    std::vector<TcpAddress> unlisten;
    std::vector<TcpConnect> connect;
    std::vector<std::int64_t> receive;
    std::vector<std::int64_t> leave;
    std::vector<std::int64_t> pause;
    std::vector<std::int64_t> resume;
    std::vector<TcpSend> send;
    std::vector<std::int64_t> finish;
    std::vector<std::int64_t> close;
};

// ---- What the program is told ----

struct TcpAccepted {
    TcpAddress peer;
    TcpAddress on;  // as `listen` named it
};

struct TcpPiece {
    std::vector<TcpBlock> blocks;
    bool last = false;
};

// One arrival, for one stream (STDSOCKET-29). `over` comes alone, as the last.
struct TcpNews {
    std::int64_t stream = 0;
    std::optional<TcpConnect> opened;
    std::optional<TcpAccepted> accepted;
    std::optional<std::int64_t> attempt;  // listen batch of accepted or not_listening
    std::optional<TcpAddress> not_listening;  // no stream: `failure` says why
    std::optional<TcpPiece> piece;
    std::optional<TcpFailure> failure;
    std::optional<bool> pressure;
    bool over = false;

    // To be let go once the cycle that took this has ended, or once nothing will take it. On
    // any thread, and also after `stop`, after the next `start`, or after the socket has gone.
    std::shared_ptr<void> token;
};

// Called with no lock held. A blocking output gets its own thread for give,
// so log can run alongside it on the socket thread.
class TcpSocketsOutput {
public:
    virtual ~TcpSocketsOutput() = default;
    virtual bool may_wait() const { return true; }
    // Only a blocking output may wait for room. It may call `send` at any
    // time. That does nothing once a `stop`, the next `start` or the destructor ends the
    // start that this news is of.
    virtual void give(TcpNews&& news) = 0;
    virtual void log(const std::string& line) = 0;
};

// ---- Settings ----

struct TcpFound {
    std::vector<std::string> addresses;  // each as numbers, as in "127.0.0.1" or "::1"
    std::string error;                   // why there is none
};

// Where the socket is, for its tests. All on its own thread, which goes on when the call
// returns.
struct TcpPlace {
    enum Kind {
        listening,  // `number` is the port
        asked,      // a connection is asked for, and its answer is waited for next
        full,       // the system takes no more bytes of the stream for now
        read,       // bytes of the stream were read from the system
        wrote,      // the system took bytes of the stream
        kept,       // bytes of the stream have arrived, and stay with the system: nothing takes them
        quiet,      // a persistent hangup is left out of the wait until reading resumes
        released,   // the stream's connection is closed
        forwarded,  // the socket took the sender's completion wakeup
        waiting,    // all that could be done is done: it waits for the network, or to be told
    };
    Kind kind;
    std::int64_t number = 0;  // of the stream, where it is not said above
};

struct TcpSocketsOptions {
    // The options of `tcp_sockets`, with its defaults.
    std::chrono::microseconds connect_timeout = std::chrono::seconds(30);
    std::optional<std::chrono::microseconds> keep_alive = std::chrono::seconds(15);  // none: off
    std::int64_t max_connections = 1'000;
    std::int64_t max_queued_bytes = 4'194'304;
    std::int64_t pressure_high_mark = 4'194'304;
    std::int64_t pressure_low_mark = 2'097'152;
    std::int64_t max_unsent = 8'388'608;
    std::function<std::unique_ptr<TcpBuffer>()> buffer;  // none: plain memory

    // What the page says in numbers, or leaves to the socket.
    std::size_t max_piece = 262'144;       // the most in one piece (STDSOCKET-2)
    std::size_t plain_buffer = 8'192;      // the size of a buffer where `buffer` is none
    std::size_t turn_bytes = 262'144;      // about what one stream reads or writes before the next
    std::size_t write_blocks = 64;         // the most blocks in one write
    std::size_t max_searches = 8;          // threads that look for addresses at a time, over all starts
    int backlog = 4'096;                   // connections that wait to be accepted: the system may allow fewer
    int keep_alive_tries = 9;              // questions without an answer (STDSOCKET-16)
    std::chrono::microseconds drain_time = std::chrono::seconds(5);       // STDSOCKET-27
    std::chrono::microseconds no_progress = std::chrono::seconds(30);     // STDSOCKET-27
    std::chrono::microseconds write_again = std::chrono::milliseconds(200);  // between two tries of it
    std::chrono::microseconds notice_after = std::chrono::seconds(10);    // nothing moves: a line in the log
    std::chrono::microseconds accept_again = std::chrono::seconds(1);     // after the system had no room for one
    // On macOS alone, where a queue of the kernel tells of connections that break.
    std::size_t break_events = 64;         // the most of them at a time
    int break_low_water = 1 << 30;         // room to write that the queue tells of: more than any buffer has
    std::chrono::microseconds breaks_again = std::chrono::seconds(1);     // after the queue failed

    // How the addresses of a name are found, which may take long. None: the system's search.
    std::function<TcpFound(const std::string& host)> search;
    std::function<void(TcpPlace)> on_place;  // for tests alone

    // Tests can advance time on the sending thread and send an empty cycle to wake the
    // socket. Both threads read this clock. With it, poll never waits for time to pass.
    std::function<std::chrono::steady_clock::time_point()> manual_time;
    // In place of a nonblocking connect, give the socket ownership of a pending descriptor.
    std::function<int()> pending_socket;
    // Scripted tests can number their isolated run from one.
    std::function<std::int64_t()> next_number;
    // Tests can stop between an offer and its claim on the sender thread.
    std::function<void()> before_claim;
    // The sender saw a pending cancellation before the socket took it.
    std::function<void()> on_retraction;
};

class TcpSockets {
public:
    // Opens nothing and starts no thread. `output` outlives the socket.
    TcpSockets(TcpSocketsOptions options, TcpSocketsOutput& output);
    // Stops and joins the socket and sender threads without waiting for the network. The output
    // must not hold `give` back by then.
    ~TcpSockets();

    TcpSockets(const TcpSockets&) = delete;
    TcpSockets& operator=(const TcpSockets&) = delete;

    // Why these options cannot be started with (STDSOCKET-24), and none where they can.
    static std::optional<std::string> refusal(const TcpSocketsOptions& options);

    // `start`, `send` and `stop` are called one at a time, on any thread, and never wait for
    // the network. Only a `send` from inside `give` may come beside another call.

    // Also after a `stop`. What was open before is then told as broken, behind the bytes that
    // had been read of it, and what listened as failed. It joins the previous threads, as the destructor does. Throws
    // `std::system_error` where the system has no pipe, queue or thread for it, and
    // `std::invalid_argument` where `refusal` has something to say.
    void start();
    // What the program says in one cycle (STDSOCKET-5 counts from its call). It does nothing
    // before a `start`. After a `stop` it says only who takes the bytes that the next start gives.
    void send(TcpCommands commands);
    // Nothing more is given, but by a call already under way. Then every connection and
    // listener is closed, and bytes not yet written are lost (STDSOCKET-11).
    void stop();

private:
    class Run;
    struct Carried;
    const TcpSocketsOptions options_;
    TcpSocketsOutput& output_;
    std::unique_ptr<Carried> carried_;  // from one start to the next
    std::unique_ptr<Run> run_;
};

}  // namespace hgl_std
