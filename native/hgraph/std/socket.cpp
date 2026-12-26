// The provider of module std.socket for hgraph (hgl_std#39, hgl_std#68).
// `hgl prepare` writes socket.hpp from the module's part `native`. A provider is one
// source file for each module, so the client's source is included here.
#include "socket.hpp"

#include "std/tcp_client.cpp"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <expected>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace hgl_native::std_hgl::socket_hgl::n_
{
namespace
{
class client final : public tcp_client_hgl, private ::hgl_std::TcpClientOutput
{
public:
    client(const options& given, connector& out) : out_(out), client_(client_options(given), *this) {}

    void start() override { client_.start(); }
    void stop() override { client_.stop(); }

    void on_input(const TcpOutput_hgl& value) override
    {
        ::std::vector<::std::string> pieces;
        pieces.reserve(value.data_hgl.size());
        for (const ::hglrt::bytes& bytes : value.data_hgl)
        {
            bytes.each_block([&pieces](::std::string_view block) { pieces.emplace_back(block); });
        }
        client_.send(::std::move(pieces), value.shutdown_hgl);
    }

private:
    static ::hgl_std::TcpClientOptions client_options(const options& given)
    {
        ::hgl_std::TcpClientOptions client;
        client.host = given.host_hgl;
        client.port = given.port_hgl;
        client.connect_timeout =
            ::std::chrono::duration_cast<::std::chrono::microseconds>(given.connect_timeout_hgl);
        client.keep_alive.reset();
        if (given.keep_alive_hgl)
        {
            client.keep_alive =
                ::std::chrono::duration_cast<::std::chrono::microseconds>(*given.keep_alive_hgl);
        }
        // Below zero is zero (STDSOCKET-5).
        client.max_unsent = static_cast<::std::size_t>(::std::max<::hgraph::Int>(given.max_unsent_hgl, 0));
        return client;
    }

    void received(::std::string&& bytes) override
    {
        out_.send_blocking(::std::optional<::hglrt::bytes>(::hglrt::bytes{::std::move(bytes)}));
    }

    void end() override { out_.send_blocking(::std::optional<::hglrt::bytes>()); }

    // The value first: from the terminal `failed` on, an offer adds nothing (CSVC-40).
    void failed(const ::hgl_std::TcpFailure& failure) override
    {
        ::hglrt::error error;
        error.code = failure.code;
        error.message = failure.message;
        out_.send_blocking(::std::unexpected(error));
        out_.end_failed(::std::move(error));
    }

    void status(::hgl_std::TcpStatus status) override
    {
        switch (status)
        {
        case ::hgl_std::TcpStatus::connecting:
            out_.set_status(::hglrt::channel_status::connecting);
            break;
        case ::hgl_std::TcpStatus::connected:
            out_.set_status(::hglrt::channel_status::connected);
            break;
        case ::hgl_std::TcpStatus::not_connected:
            out_.set_status(::hglrt::channel_status::not_connected);
            break;
        }
    }

    connector& out_;
    ::hgl_std::TcpClient client_;  // last: its threads end before the rest goes
};
}

::std::unique_ptr<tcp_client_hgl> tcp_client_hgl::make(const options& given, connector& out)
{
    return ::std::make_unique<client>(given, out);
}
}
