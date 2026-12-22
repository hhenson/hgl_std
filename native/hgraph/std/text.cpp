// The provider of module std.text for hgraph. hgl prepare wrote this file once and
// does not change it. Define here each function text.hpp declares.
#include "text.hpp"

namespace hgl_native::std_hgl::text_hgl::n_
{
// STDTEXT-2 to STDTEXT-6. A text is UTF-8, in which one character's bytes never
// match inside another's, so a match of bytes is a match of characters.
::hglrt::list<::hgraph::Str> split_text_hgl(const ::hgraph::Str& text_hgl, const ::hgraph::Str& separator_hgl)
{
    // `separator_hgl` is not empty: `split` has checked it (STDTEXT-8).
    ::hglrt::list<::hgraph::Str> fields;
    ::hgraph::Str::size_type begin = 0;
    for (auto found = text_hgl.find(separator_hgl); found != ::hgraph::Str::npos;
         found = text_hgl.find(separator_hgl, begin))
    {
        fields.push_back(text_hgl.substr(begin, found - begin));
        begin = found + separator_hgl.size();
    }
    fields.push_back(text_hgl.substr(begin));
    return fields;
}
}
