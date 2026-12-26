// The provider of module std.socket for hgraph (hgl_std#101, hgl_std#102). `hgl prepare`
// writes socket.hpp from the module's part `native`. A provider is one source file for each
// module, so the socket's source is included here.
#include "socket.hpp"

#include "std/tcp_sockets.cpp"

#include <hglrt/failure.h>
#include <hgraph/runtime/logger.h>

#include <chrono>
#include <cstddef>
#include <expected>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace hgl_native::std_hgl::socket_hgl::n_
{
struct TcpStream_hgl::data
{
    ::hgraph::Int number;
    TcpAddress_hgl peer;
};

// A stream is its number, whatever its peer (STDSOCKET-17).
bool TcpStream_hgl::same(const data& lhs, const data& rhs) { return lhs.number == rhs.number; }

::std::size_t TcpStream_hgl::hash(const data& value) { return ::std::hash<::hgraph::Int>{}(value.number); }

::hgraph::Str TcpStream_hgl::text(const data& value)
{
    return "TcpStream(" + ::std::to_string(value.number) + ", " + value.peer.host_hgl + ":" +
           ::std::to_string(value.peer.port_hgl) + ")";
}

TcpAddress_hgl TcpStream_hgl::peer_hgl(const data& value) { return value.peer; }

TcpStream_hgl tcp_stream_hgl(::hgraph::Int number_hgl, const TcpAddress_hgl& peer_hgl)
{
    return {::std::make_shared<const TcpStream_hgl::data>(number_hgl, peer_hgl)};
}

::hgraph::Int number_of_hgl(const TcpStream_hgl& stream_hgl) { return stream_hgl.held->number; }

namespace
{
// A buffer of the run's pool, or of the option's (CAP-9).
class pool_buffer final : public ::hgl_std::TcpBuffer
{
public:
    explicit pool_buffer(::hglrt::open_buffer&& buffer) : buffer_(::std::move(buffer)) {}

    char* data() override { return buffer_.data(); }
    ::std::size_t capacity() const override { return buffer_.capacity(); }
    ::hglrt::bytes close(::std::size_t size) { return ::std::move(buffer_).close(size); }

private:
    ::hglrt::open_buffer buffer_;
};

::hgl_std::TcpAddress address_of(const TcpAddress_hgl& address) { return {address.host_hgl, address.port_hgl}; }
TcpAddress_hgl address_of(::hgl_std::TcpAddress&& address) { return {::std::move(address.host), address.port}; }

// Shares the blocks of `bytes`, and copies none.
::hgl_std::TcpData data_of(const ::hglrt::bytes& bytes)
{
    auto held = ::std::make_shared<const ::hglrt::bytes>(bytes);
    ::hgl_std::TcpData data;
    held->each_block([&data](::std::string_view block) { data.blocks.push_back(block); });
    data.owner = ::std::move(held);
    return data;
}

::hgl_std::TcpCommands commands_of(const TcpCommands_hgl& given)
{
    ::hgl_std::TcpCommands said;
    for (const auto& on : given.listen_hgl) said.listen.push_back(address_of(on));
    for (const auto& on : given.unlisten_hgl) said.unlisten.push_back(address_of(on));
    for (const auto& each : given.connect_hgl)
    {
        said.connect.push_back({::std::make_shared<const TcpConnect_hgl>(each), address_of(each.to_hgl)});
    }
    said.receive.assign(given.receive_hgl.begin(), given.receive_hgl.end());
    said.leave.assign(given.leave_hgl.begin(), given.leave_hgl.end());
    said.pause.assign(given.pause_hgl.begin(), given.pause_hgl.end());
    said.resume.assign(given.resume_hgl.begin(), given.resume_hgl.end());
    for (const auto& each : given.send_hgl)
    {
        said.send.push_back({each.stream_hgl, data_of(each.data_hgl), each.last_hgl});
    }
    said.finish.assign(given.finish_hgl.begin(), given.finish_hgl.end());
    said.close.assign(given.close_hgl.begin(), given.close_hgl.end());
    return said;
}

TcpEvent_hgl::delta event_of(::hgl_std::TcpNews& news)
{
    TcpEvent_hgl::delta event;
    if (news.opened) event.opened_hgl = *static_cast<const TcpConnect_hgl*>(news.opened->key.get());
    if (news.accepted)
    {
        event.accepted_hgl = TcpAccepted_hgl{address_of(::std::move(news.accepted->peer)),
                                             address_of(::std::move(news.accepted->on))};
    }
    if (news.not_listening) event.not_listening_hgl = address_of(::std::move(*news.not_listening));
    if (news.piece)
    {
        TcpPiece_hgl piece{{}, news.piece->last};
        for (auto& block : news.piece->blocks)
        {
            piece.data_hgl.append(static_cast<pool_buffer&>(*block.buffer).close(block.size));
        }
        event.received_hgl = ::std::move(piece);
    }
    if (news.failure)
    {
        ::hglrt::error error;
        error.code = ::std::move(news.failure->code);
        error.message = ::std::move(news.failure->message);
        event.received_hgl = ::std::unexpected(::std::move(error));
    }
    event.pressure_hgl = news.pressure;
    return event;
}

class sockets final : public tcp_sockets_hgl, private ::hgl_std::TcpSocketsOutput
{
public:
    sockets(const options& given, connector& out)
        : out_(out), options_(socket_options(given)), sockets_(options_, *this)
    {
    }

    void start() override
    {
        if (const auto why = ::hgl_std::TcpSockets::refusal(options_))
        {
            ::hglrt::fail("numeric.out_of_range", "tcp_sockets: " + *why);
        }
        sockets_.start();
        // One status for the whole socket (STDSOCKET-13).
        out_.set_status(::hglrt::channel_status::connected);
    }
    void stop() override { sockets_.stop(); }
    void on_input(const TcpCommands_hgl& value) override { sockets_.send(commands_of(value)); }

private:
    static ::hgl_std::TcpSocketsOptions socket_options(const options& given)
    {
        using microseconds = ::std::chrono::microseconds;
        ::hgl_std::TcpSocketsOptions made;
        made.connect_timeout = ::std::chrono::duration_cast<microseconds>(given.connect_timeout_hgl);
        made.keep_alive.reset();
        if (given.keep_alive_hgl) made.keep_alive = ::std::chrono::duration_cast<microseconds>(*given.keep_alive_hgl);
        made.max_connections = given.max_connections_hgl;
        made.max_queued_bytes = given.max_queued_bytes_hgl;
        made.pressure_high_mark = given.pressure_high_mark_hgl;
        made.pressure_low_mark = given.pressure_low_mark_hgl;
        made.max_unsent = given.max_unsent_hgl;
        made.buffer = [pool = given.pool_hgl] { return ::std::make_unique<pool_buffer>(pool.take()); };
        return made;
    }

    // `news.token` is let go once the cycle that took this has ended (CSVC-9, item 9).
    void give(::hgl_std::TcpNews&& news) override
    {
        ::hglrt::dict_delta<::hgraph::Int, TcpEvent_hgl, TcpEvent_hgl::delta> delta;
        if (news.over)
        {
            delta.removed.insert(news.stream);
        }
        else
        {
            delta.updated.emplace(news.stream, event_of(news));
        }
        out_.send_blocking(::std::move(delta), ::std::move(news.token));
    }

    void log(const ::std::string& line) override { ::hgraph::log::logger().log(spdlog::level::warn, line); }

    connector& out_;
    const ::hgl_std::TcpSocketsOptions options_;
    ::hgl_std::TcpSockets sockets_;  // last: its thread ends before the rest goes
};
}

::std::unique_ptr<tcp_sockets_hgl> tcp_sockets_hgl::make(const options& given, connector& out)
{
    return ::std::make_unique<sockets>(given, out);
}
}
