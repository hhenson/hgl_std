// Written by hgl prepare, format 5: the provider of module std.socket for hgraph. Do not edit.
#pragma once

#include <cstddef>
#include <hglrt/buffer_pool.h>
#include <hglrt/bytes.h>
#include <hglrt/collections.h>
#include <hglrt/connector.h>
#include <hglrt/service_ids.h>
#include <hglrt/values.h>
#include <hgraph/types/primitive_types.h>
#include <hgraph/util/date_time.h>
#include <memory>
#include <optional>
#include <tuple>

namespace hgl_native::std_hgl::socket_hgl::n_
{
struct TcpAddress_hgl
{
    ::hgraph::Str host_hgl;
    ::hgraph::Int port_hgl;
};

struct TcpStream_hgl
{
    /// What a value holds. The author defines it, and the functions below.
    struct data;

    static bool same(const data& lhs, const data& rhs);
    static ::std::size_t hash(const data& value);
    static ::hgraph::Str text(const data& value);
    static ::hgl_native::std_hgl::socket_hgl::n_::TcpAddress_hgl peer_hgl(const data& value);

    ::std::shared_ptr<const data> held;

    friend bool operator==(const TcpStream_hgl& lhs, const TcpStream_hgl& rhs)
    {
        return lhs.held == rhs.held || (lhs.held && rhs.held && same(*lhs.held, *rhs.held));
    }
};

::hgl_native::std_hgl::socket_hgl::n_::TcpStream_hgl tcp_stream_hgl(::hgraph::Int number_hgl, const ::hgl_native::std_hgl::socket_hgl::n_::TcpAddress_hgl& peer_hgl);
::hgraph::Int number_of_hgl(const ::hgl_native::std_hgl::socket_hgl::n_::TcpStream_hgl& stream_hgl);

struct TcpConnect_hgl
{
    ::std::tuple<::hglrt::requestor_id, ::hglrt::request_id> key_hgl;
    ::hgl_native::std_hgl::socket_hgl::n_::TcpAddress_hgl to_hgl;
};

struct TcpAccepted_hgl
{
    ::hgl_native::std_hgl::socket_hgl::n_::TcpAddress_hgl peer_hgl;
    ::hgl_native::std_hgl::socket_hgl::n_::TcpAddress_hgl on_hgl;
};

struct TcpPiece_hgl
{
    ::hglrt::bytes data_hgl;
    ::hgraph::Bool last_hgl;
};

struct TcpEvent_hgl
{
    ::hgraph::Int attempt_hgl;
    ::hgl_native::std_hgl::socket_hgl::n_::TcpConnect_hgl opened_hgl;
    ::hgl_native::std_hgl::socket_hgl::n_::TcpAccepted_hgl accepted_hgl;
    ::hgl_native::std_hgl::socket_hgl::n_::TcpAddress_hgl not_listening_hgl;
    ::hglrt::result<::hgl_native::std_hgl::socket_hgl::n_::TcpPiece_hgl> received_hgl;
    ::hgraph::Bool pressure_hgl;

    struct delta
    {
        ::std::optional<::hgraph::Int> attempt_hgl{};
        ::std::optional<::hgl_native::std_hgl::socket_hgl::n_::TcpConnect_hgl> opened_hgl{};
        ::std::optional<::hgl_native::std_hgl::socket_hgl::n_::TcpAccepted_hgl> accepted_hgl{};
        ::std::optional<::hgl_native::std_hgl::socket_hgl::n_::TcpAddress_hgl> not_listening_hgl{};
        ::std::optional<::hglrt::result<::hgl_native::std_hgl::socket_hgl::n_::TcpPiece_hgl>> received_hgl{};
        ::std::optional<::hgraph::Bool> pressure_hgl{};
        ::hglrt::set<::hgraph::Str> removed{};
    };
};

struct TcpSend_hgl
{
    ::hgraph::Int stream_hgl;
    ::hglrt::bytes data_hgl;
    ::hgraph::Bool last_hgl;
};

struct TcpCommands_hgl
{
    ::hgraph::Int attempt_hgl;
    ::hglrt::set<::hgraph::Int> taken_hgl;
    ::hglrt::list<::hgl_native::std_hgl::socket_hgl::n_::TcpAddress_hgl> listen_hgl;
    ::hglrt::list<::hgl_native::std_hgl::socket_hgl::n_::TcpAddress_hgl> unlisten_hgl;
    ::hglrt::list<::hgl_native::std_hgl::socket_hgl::n_::TcpConnect_hgl> connect_hgl;
    ::hglrt::set<::hgraph::Int> receive_hgl;
    ::hglrt::set<::hgraph::Int> leave_hgl;
    ::hglrt::set<::hgraph::Int> pause_hgl;
    ::hglrt::set<::hgraph::Int> resume_hgl;
    ::hglrt::list<::hgl_native::std_hgl::socket_hgl::n_::TcpSend_hgl> send_hgl;
    ::hglrt::set<::hgraph::Int> finish_hgl;
    ::hglrt::set<::hgraph::Int> close_hgl;
};

struct tcp_sockets_hgl
{
    struct options
    {
        ::hgraph::TimeDelta connect_timeout_hgl;
        ::std::optional<::hgraph::TimeDelta> keep_alive_hgl;
        ::hgraph::Int max_connections_hgl;
        ::hgraph::Int max_queued_bytes_hgl;
        ::hgraph::Int pressure_high_mark_hgl;
        ::hgraph::Int pressure_low_mark_hgl;
        ::hgraph::Int max_unsent_hgl;
        ::hglrt::BufferPool pool_hgl;
    };
    using connector = ::hglrt::connector<::hglrt::dict_delta<::hgraph::Int, ::hgl_native::std_hgl::socket_hgl::n_::TcpEvent_hgl, ::hgl_native::std_hgl::socket_hgl::n_::TcpEvent_hgl::delta>>;

    /// The one function the author defines.
    static ::std::unique_ptr<tcp_sockets_hgl> make(const options& given, connector& out);

    virtual ~tcp_sockets_hgl() = default;
    virtual void start() = 0;
    virtual void stop() = 0;
    virtual void on_input(const ::hgl_native::std_hgl::socket_hgl::n_::TcpCommands_hgl& value) = 0;
};
}
