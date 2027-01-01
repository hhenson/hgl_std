// One line of comma-separated values to its fields and back, for the provider of
// std.csv. The rules STDCSV-3 to STDCSV-6 are those of the page spec/csv.md.
// Written by hand: no module is called std.csv_line, so `hgl prepare` writes no header
// of this name. It uses no header of hgraph, so its tests need only a compiler.
#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace hgl_std {

struct CsvFields {
    std::vector<std::string> fields;
    std::optional<std::string> problem;  // why the line has no fields; `fields` is then empty
};

// `separator` and `quote` are each one character in UTF-8, so one to four bytes, and
// differ. All text is UTF-8: a match of bytes is a match of characters.
CsvFields split_csv(std::string_view line, std::string_view separator, std::string_view quote);

// Adds `field` to `line`, quoted where it has to be.
void append_csv(std::string& line, std::string_view field, std::string_view separator, std::string_view quote);

}  // namespace hgl_std
