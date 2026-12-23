// Written by hgl prepare, format 1: the provider of module std.file for hgraph. Do not edit.
#pragma once

#include <hglrt/connector.h>
#include <hgraph/types/primitive_types.h>
#include <memory>
#include <optional>

namespace hgl_native::std_hgl::file_hgl::n_
{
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
