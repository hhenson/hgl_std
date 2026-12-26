// Written by hgl prepare, format 3: the provider of module std.socket for hgraph. Do not edit.
#pragma once

#include <cstddef>
#include <hgraph/types/primitive_types.h>
#include <memory>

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
}
