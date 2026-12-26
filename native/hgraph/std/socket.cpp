// The provider of module std.socket for hgraph (hgl_std#101). `hgl prepare` writes
// socket.hpp from the module's part `native`.
#include "socket.hpp"

#include <cstddef>
#include <functional>
#include <memory>
#include <string>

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
}
