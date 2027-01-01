// Written by hgl prepare, format 3: the provider of module std.csv for hgraph. Do not edit.
#pragma once

#include <hglrt/values.h>
#include <hgraph/types/primitive_types.h>
#include <optional>

namespace hgl_native::std_hgl::csv_hgl::n_
{
struct SplitFields_hgl
{
    ::hglrt::list<::hgraph::Str> fields_hgl;
    ::std::optional<::hgraph::Str> problem_hgl;
};

::hgl_native::std_hgl::csv_hgl::n_::SplitFields_hgl split_fields_hgl(const ::hgraph::Str& line_hgl, const ::hgraph::Str& separator_hgl, const ::hgraph::Str& quote_hgl);
::hgraph::Str join_fields_hgl(const ::hglrt::list<::hgraph::Str>& fields_hgl, const ::hgraph::Str& separator_hgl, const ::hgraph::Str& quote_hgl);
}
