// Written by hgl prepare, format 1: the provider of module std.socket for hgraph. Do not edit.
#pragma once

#include <hglrt/connector.h>
#include <hglrt/values.h>
#include <hgraph/types/primitive_types.h>
#include <hgraph/util/date_time.h>
#include <memory>
#include <optional>

namespace hgl_native::std_hgl::socket_hgl::n_
{
struct TcpOutput_hgl
{
    ::hglrt::list<::hgraph::Str> lines_hgl;
    ::hgraph::Bool shutdown_hgl;
};

struct tcp_client_hgl
{
    struct options
    {
        ::hgraph::Str host_hgl;
        ::hgraph::Int port_hgl;
        ::hgraph::TimeDelta connect_timeout_hgl;
        ::std::optional<::hgraph::TimeDelta> keep_alive_hgl;
        ::hgraph::Int max_line_length_hgl;
        ::hgraph::Int max_unsent_hgl;
    };
    using connector = ::hglrt::connector<::hglrt::result<::std::optional<::hgraph::Str>>>;

    /// The one function the author defines.
    static ::std::unique_ptr<tcp_client_hgl> make(const options& given, connector& out);

    virtual ~tcp_client_hgl() = default;
    virtual void start() = 0;
    virtual void stop() = 0;
    virtual void on_input(const ::hgl_native::std_hgl::socket_hgl::n_::TcpOutput_hgl& value) = 0;
};
}
