// Written by hgl prepare, format 3: the provider of module std.file for hgraph. Do not edit.
#pragma once

#include <hglrt/connector.h>
#include <hglrt/values.h>
#include <hgraph/types/primitive_types.h>
#include <memory>
#include <optional>

namespace hgl_native::std_hgl::file_hgl::n_
{
struct FileLines_hgl
{
    ::hglrt::list<::hgraph::Str> lines_hgl;
    ::std::optional<::hgraph::Str> code_hgl;
    ::hgraph::Str message_hgl;
};

::hgl_native::std_hgl::file_hgl::n_::FileLines_hgl read_file_lines_hgl(const ::hgraph::Str& file_name_hgl, ::hgraph::Int max_line_length_hgl);

struct file_reader_hgl
{
    struct options
    {
        ::hgraph::Str file_name_hgl;
        ::hgraph::Bool follow_hgl;
        ::hgraph::Int max_line_length_hgl;
    };
    using connector = ::hglrt::connector<::hglrt::result<::std::optional<::hgraph::Str>>>;

    /// The one function the author defines.
    static ::std::unique_ptr<file_reader_hgl> make(const options& given, connector& out);

    virtual ~file_reader_hgl() = default;
    virtual void start() = 0;
    virtual void stop() = 0;
};
}
