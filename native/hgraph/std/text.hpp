// Written by hgl prepare, format 4: the provider of module std.text for hgraph. Do not edit.
#pragma once

#include <hglrt/bytes.h>
#include <hglrt/values.h>
#include <hgraph/types/primitive_types.h>
#include <optional>

namespace hgl_native::std_hgl::text_hgl::n_
{
::hglrt::list<::hgraph::Str> split_text_hgl(const ::hgraph::Str& text_hgl, const ::hgraph::Str& separator_hgl);
::hgraph::Str slice_text_hgl(const ::hgraph::Str& text_hgl, ::hgraph::Bool holds_begin_hgl, ::hgraph::Bool holds_end_hgl, ::hgraph::Int begin_hgl, ::std::optional<::hgraph::Int> end_hgl);
::std::optional<::hgraph::Int> find_text_hgl(const ::hgraph::Str& text_hgl, const ::hgraph::Str& sought_hgl);
::std::optional<::hgraph::Int> find_bytes_hgl(const ::hglrt::bytes& data_hgl, const ::hglrt::bytes& sought_hgl);
::hgraph::Str trim_text_hgl(const ::hgraph::Str& text_hgl);
::hgraph::Str lower_text_hgl(const ::hgraph::Str& text_hgl);
}
