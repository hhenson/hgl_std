// Tests of hgl_std::split_csv and hgl_std::append_csv (hgl_std#215): the rules STDCSV-3
// to STDCSV-5 of the page spec/csv.md.
//
// Build and run from the repository's top, with a C++20 compiler and nothing else:
//   g++ -std=c++20 -I native/hgraph native/hgraph/std/csv_line.cpp
//       tests/native/hgraph/std/csv_line_test.cpp -o csv_line_test && ./csv_line_test
#include "std/csv_line.hpp"

#include <cstddef>
#include <cstdio>
#include <string>
#include <string_view>
#include <vector>

namespace {

using Fields = std::vector<std::string>;

int failures = 0;

#define CHECK(condition)                                                          \
    do {                                                                          \
        if (!(condition)) {                                                       \
            std::fprintf(stderr, "%s:%d: %s: failed: %s\n", __FILE__, __LINE__,   \
                         __func__, #condition);                                   \
            ++failures;                                                           \
        }                                                                         \
    } while (false)

Fields split(std::string_view line, std::string_view separator = ",", std::string_view quote = "\"") {
    const auto found = hgl_std::split_csv(line, separator, quote);
    return found.problem ? Fields{"problem", *found.problem} : found.fields;
}

std::string join(const Fields& fields, std::string_view separator = ",", std::string_view quote = "\"") {
    std::string line;
    for (std::size_t at = 0; at < fields.size(); ++at) {
        if (at > 0) line += separator;
        hgl_std::append_csv(line, fields[at], separator, quote);
    }
    return line;
}

void fields_of_a_line() {
    CHECK((split("") == Fields{""}));
    CHECK((split("a,,b,") == Fields{"a", "", "b", ""}));
    CHECK((split(" a ,b\"c\"") == Fields{" a ", "b\"c\""}));
    CHECK((split("\"a,b\",\"\",\"\"\"\"") == Fields{"a,b", "", "\""}));
    CHECK((split("\"a\",") == Fields{"a", ""}));
}

void a_wrong_quote() {
    CHECK((split("a,\"") == Fields{"problem", "field 2 has a quote that does not close: \" (line: a,\")"}));
    CHECK((split("\"a\"\"") == Fields{"problem", "field 1 has a quote that does not close: \"a\"\" (line: \"a\"\")"}));
    CHECK((split("\"a\" ,b") == Fields{"problem", "field 1 has text after its closing quote: \"a\"  (line: \"a\" ,b)"}));
    CHECK(hgl_std::split_csv("a,\"b", ",", "\"").fields.empty());
}

// A message repeats 200 bytes of the field and of the line, and never a part of a
// character (STDCSV-4).
void a_long_text_is_cut() {
    const std::string euro = "\xE2\x82\xAC";
    const auto unclosed = [](const std::string& line, const std::string& field_shown,
                             const std::string& line_shown) {
        const auto found = hgl_std::split_csv(line, ",", "\"");
        CHECK(found.problem == "field 2 has a quote that does not close: " + field_shown +
                                   " (line: " + line_shown + ")");
    };
    const auto as = [](std::size_t count) { return std::string(count, 'a'); };
    // The line has two bytes more than the field, `b,`.
    unclosed("b,\"" + as(197), "\"" + as(197), "b,\"" + as(197));
    unclosed("b,\"" + as(198), "\"" + as(198), "b,\"" + as(197) + "...");
    unclosed("b,\"" + as(199), "\"" + as(199), "b,\"" + as(197) + "...");
    unclosed("b,\"" + as(200), "\"" + as(199) + "...", "b,\"" + as(197) + "...");
    // A character of three bytes that ends at the limit, and one that the limit divides.
    unclosed("b,\"" + as(196) + euro + "a", "\"" + as(196) + euro + "...",
             "b,\"" + as(196) + "...");
    unclosed("b,\"" + as(194) + euro + euro, "\"" + as(194) + euro + "...",
             "b,\"" + as(194) + euro + "...");
    unclosed("b,\"" + as(197) + euro, "\"" + as(197) + "...", "b,\"" + as(197) + "...");
}

// Every text of up to five of these characters, as one field and as two.
void every_short_text_comes_back() {
    for (const auto& [separator, quote] : std::vector<std::pair<std::string, std::string>>{
             {",", "\""}, {"\xE2\x86\x92", "'"}, {"\t", "\xC3\xA9"}}) {
        const std::vector<std::string> parts{"a", separator, quote, "\n", "\r"};
        std::vector<std::string> texts{""};
        for (std::size_t begin = 0, length = 0; length < 5; ++length) {
            const std::size_t end = texts.size();
            for (; begin < end; ++begin)
                for (const auto& part : parts) texts.push_back(texts[begin] + part);
        }
        for (const auto& text : texts) {
            CHECK((split(join({text}, separator, quote), separator, quote) == Fields{text}));
            CHECK((split(join({text, "b", text}, separator, quote), separator, quote) == Fields{text, "b", text}));
        }
    }
    CHECK(join({"a b", "", "x,y", "\""}) == "a b,,\"x,y\",\"\"\"\"");
}

}  // namespace

int main() {
    fields_of_a_line();
    a_wrong_quote();
    a_long_text_is_cut();
    every_short_text_comes_back();
    if (failures == 0) std::puts("csv_line: every check passed");
    return failures == 0 ? 0 : 1;
}
