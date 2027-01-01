// The provider of module std.csv for hgraph (hgl_std#215). `hgl prepare` writes csv.hpp
// from the module's part `native`. A provider is one source file for each module, so
// the source that does the work is included here.
#include "csv.hpp"

#include "std/csv_line.cpp"

#include <utility>

namespace hgl_native::std_hgl::csv_hgl::n_
{
// STDCSV-3, STDCSV-4. `csv_fields` has checked the settings (STDCSV-2).
SplitFields_hgl split_fields_hgl(const ::hgraph::Str& line_hgl, const ::hgraph::Str& separator_hgl,
                                 const ::hgraph::Str& quote_hgl)
{
    auto found = ::hgl_std::split_csv(line_hgl, separator_hgl, quote_hgl);
    SplitFields_hgl split;
    for (auto& field : found.fields) split.fields_hgl.push_back(::std::move(field));
    split.problem_hgl = ::std::move(found.problem);
    return split;
}

// STDCSV-5. `csv_line` has checked the settings (STDCSV-2).
::hgraph::Str join_fields_hgl(const ::hglrt::list<::hgraph::Str>& fields_hgl, const ::hgraph::Str& separator_hgl,
                              const ::hgraph::Str& quote_hgl)
{
    ::std::string line;
    bool first = true;
    for (const auto& field : fields_hgl)
    {
        if (!first) line += separator_hgl;
        first = false;
        ::hgl_std::append_csv(line, field, separator_hgl, quote_hgl);
    }
    return line;
}
}
