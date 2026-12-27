// STDTEXT-19: compare the provider's compressed table with the pinned Unicode files.
#include "std/lower_table.hpp"

#include <algorithm>
#include <charconv>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <ranges>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {
namespace table = hgl_std::lower_table;
using Mapping = std::map<char32_t, std::u32string>;
using Points = std::set<char32_t>;

char32_t point(std::string_view text) {
    unsigned int value = 0;
    const auto [end, error] = std::from_chars(text.begin(), text.end(), value, 16);
    if (error != std::errc{} || end != text.end() || value > 0x10FFFF)
        throw std::runtime_error("invalid code point: " + std::string(text));
    return value;
}

template <typename Read>
void records(const std::filesystem::path& path, Read read) {
    std::ifstream file(path);
    if (!file) throw std::runtime_error("cannot read " + path.string());
    for (std::string line; std::getline(file, line);) {
        std::string_view item(line);
        item = item.substr(0, item.find('#'));
        if (item.find_first_not_of(" \t\r") == item.npos) continue;
        std::vector<std::string_view> fields;
        for (const auto field : item | std::views::split(';')) {
            std::string_view value(field.begin(), field.end());
            const auto first = value.find_first_not_of(" \t\r");
            fields.push_back(first == value.npos ? std::string_view{}
                : value.substr(first, value.find_last_not_of(" \t\r") - first + 1));
        }
        read(fields);
    }
    if (!file.eof()) throw std::runtime_error("cannot finish reading " + path.string());
}

template <typename Set>
void add_range(Set& result, char32_t first, char32_t last) {
    if (first > last || last > 0x10FFFF) throw std::runtime_error("invalid range");
    for (char32_t cp = first; cp <= last; ++cp)
        if (!result.insert(cp).second) throw std::runtime_error("overlapping ranges");
}

template <typename Ranges>
Points table_points(const Ranges& ranges) {
    if (!std::ranges::is_sorted(ranges, {}, &table::Range::first))
        throw std::runtime_error("unordered table ranges");
    Points result;
    for (auto [first, last] : ranges) add_range(result, first, last);
    return result;
}

void verify(const std::filesystem::path& dir) {
    Mapping expected;
    records(dir / "UnicodeData.txt", [&](const auto& row) {
        if (!row.at(13).empty()) expected.emplace(point(row[0]), std::u32string(1, point(row[13])));
    });
    records(dir / "SpecialCasing.txt", [&](const auto& row) {
        const auto condition = row.at(4);
        const auto from = point(row[0]);
        if (condition == "Final_Sigma") {
            if (from != 0x03A3 || row[1] != "03C2")
                throw std::runtime_error("unexpected Final_Sigma mapping");
            return; // text.cpp handles the contextual mapping.
        }
        if (!condition.empty()) {
            const auto locale = condition.substr(0, condition.find(' '));
            if (locale != "az" && locale != "lt" && locale != "tr")
                throw std::runtime_error("unknown SpecialCasing condition");
            return;
        }
        std::u32string lower;
        std::istringstream words{std::string(row[1])};
        for (std::string word; words >> word;) lower.push_back(point(word));
        if (lower == std::u32string(1, from)) expected.erase(from);
        else expected[from] = std::move(lower);
    });

    Mapping actual;
    if (!std::ranges::is_sorted(table::runs, {}, &table::Run::first)
            || !std::ranges::is_sorted(table::specials, {}, &table::Special::from))
        throw std::runtime_error("unordered lowercase table");
    // The provider searches by the start of each run, so spans cannot intersect.
    for (std::size_t i = 1; i < std::size(table::runs); ++i)
        if (table::runs[i - 1].last >= table::runs[i].first)
            throw std::runtime_error("overlapping lowercase run spans");
    for (auto [first, last, step, offset] : table::runs) {
        if (first > last || last > 0x10FFFF || (step != 1 && step != 2) || (last - first) % step != 0)
            throw std::runtime_error("invalid lowercase run");
        for (auto cp = first; cp <= last; cp += step) {
            const auto lower = static_cast<std::int64_t>(cp) + offset;
            if (lower < 0 || lower > 0x10FFFF
                    || !actual.emplace(cp, std::u32string(1, static_cast<char32_t>(lower))).second)
                throw std::runtime_error("invalid or overlapping lowercase run");
        }
    }
    for (auto [from, to] : table::specials)
        if (!actual.emplace(from, std::u32string(to)).second)
            throw std::runtime_error("overlapping lowercase special mapping");
    if (actual != expected) throw std::runtime_error("lowercase mappings differ from Unicode");

    Points cased, ignorable;
    records(dir / "DerivedCoreProperties.txt", [&](const auto& row) {
        const auto field = row.at(0);
        const auto property = row.at(1);
        if (property != "Cased" && property != "Case_Ignorable") return;
        const auto dots = field.find("..");
        const auto first = point(field.substr(0, dots));
        const auto last = dots == field.npos ? first : point(field.substr(dots + 2));
        add_range(property == "Cased" ? cased : ignorable, first, last);
    });
    if (cased != table_points(table::cased) || ignorable != table_points(table::case_ignorable))
        throw std::runtime_error("Cased or Case_Ignorable differs from Unicode");
}
}

int main(int argc, char** argv) {
    try {
        if (argc != 2) throw std::runtime_error("expected the pinned Unicode data directory");
        verify(argv[1]);
        std::cout << "lower-table: matches Unicode lowercase data\n";
    } catch (const std::exception& error) {
        std::cerr << "lower-table: " << error.what() << '\n';
        return 1;
    }
}
