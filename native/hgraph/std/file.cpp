// The provider of module std.file for hgraph (hgl_std#39, hgl_std#63).
// Nothing compiles this file yet. `hgl prepare` writes file.hpp from the module's
// native.hgl, and neither is here: both wait for the compiler (hgl-compiler#2357,
// hgl-compiler#2001). It is written to the shape those issues fix.
#include "file.hpp"

#include "std/file_reader.hpp"

#include <algorithm>
#include <cstddef>
#include <expected>
#include <memory>
#include <optional>
#include <string>
#include <utility>

namespace hgl_native::std_hgl::file_hgl::n_
{
namespace
{
class reader final : public file_reader_hgl, private ::hgl_std::FileOutput
{
public:
    reader(const options& given, connector& out) : out_(out), reader_(read_options(given), *this) {}

    void start() override { reader_.start(); }
    void stop() override { reader_.stop(); }

private:
    static ::hgl_std::FileReaderOptions read_options(const options& given)
    {
        ::hgl_std::FileReaderOptions read;
        read.file_name = given.file_name_hgl;
        read.follow = given.follow_hgl;
        // Below zero is zero: only blank lines are short enough.
        read.max_line_length = static_cast<::std::size_t>(::std::max<::hgraph::Int>(given.max_line_length_hgl, 0));
        return read;
    }

    void line(::std::string&& text) override
    {
        out_.send_blocking(::std::optional<::hgraph::Str>(::std::move(text)));
    }

    void end() override { out_.send_blocking(::std::optional<::hgraph::Str>()); }

    // The value first: from the terminal `failed` on, an offer adds nothing (CSVC-40).
    void failed(const ::hgl_std::FileFailure& failure) override
    {
        ::hglrt::error error;
        error.code = failure.code;
        error.message = failure.message;
        out_.send_blocking(::std::unexpected(error));
        out_.end_failed(::std::move(error));
    }

    void status(::hgl_std::FileStatus status) override
    {
        switch (status)
        {
        case ::hgl_std::FileStatus::connecting:
            out_.set_status(::hglrt::channel_status::connecting);
            break;
        case ::hgl_std::FileStatus::connected:
            out_.set_status(::hglrt::channel_status::connected);
            break;
        case ::hgl_std::FileStatus::not_connected:
            out_.set_status(::hglrt::channel_status::not_connected);
            break;
        }
    }

    connector& out_;
    ::hgl_std::FileReader reader_;  // last: its thread ends before the rest goes
};
}

::std::unique_ptr<file_reader_hgl> file_reader_hgl::make(const options& given, connector& out)
{
    return ::std::make_unique<reader>(given, out);
}
}
