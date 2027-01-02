// The provider of module std.file for hgraph (hgl_std#39, hgl_std#63).
// `hgl prepare` writes file.hpp from the module's part `native`. A provider is one
// source file for each module, so the reader's source is included here.
#include "file.hpp"

#include "std/file_reader.cpp"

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
// Below zero is zero: only blank lines are short enough (STDFILE-8).
::std::size_t line_limit(::hgraph::Int max_line_length)
{
    return static_cast<::std::size_t>(::std::max<::hgraph::Int>(max_line_length, 0));
}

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
        read.max_line_length = line_limit(given.max_line_length_hgl);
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

// What `read_lines` gives: every line, or the failure alone (STDFILE-15).
class kept_lines final : public ::hgl_std::FileOutput
{
public:
    FileLines_hgl read;

    void line(::std::string&& text) override { read.lines_hgl.push_back(::std::move(text)); }
    void end() override {}
    void status(::hgl_std::FileStatus) override {}

    void failed(const ::hgl_std::FileFailure& failure) override
    {
        read.lines_hgl = {};
        read.code_hgl = failure.code;
        read.message_hgl = failure.message;
    }
};
}

// STDFILE-14 to STDFILE-16.
FileLines_hgl read_file_lines_hgl(const ::hgraph::Str& file_name_hgl, ::hgraph::Int max_line_length_hgl)
{
    ::hgl_std::FileReaderOptions options;
    options.file_name = file_name_hgl;
    options.max_line_length = line_limit(max_line_length_hgl);
    kept_lines kept;
    ::hgl_std::FileReader::read_here(::std::move(options), kept);
    return ::std::move(kept.read);
}

::std::unique_ptr<file_reader_hgl> file_reader_hgl::make(const options& given, connector& out)
{
    return ::std::make_unique<reader>(given, out);
}
}
