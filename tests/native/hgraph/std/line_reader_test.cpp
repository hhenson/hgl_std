// Tests of hgl_std::LineReader (hgl_std#45). The rule numbers are the issue's.
// Build and run from the repository's top, with a C++20 compiler and nothing else:
//   g++ -std=c++20 -I native/hgraph native/hgraph/std/line_reader.cpp
//       tests/native/hgraph/std/line_reader_test.cpp -o line_reader_test && ./line_reader_test
#include "std/line_reader.hpp"

#include <cstddef>
#include <cstdio>
#include <initializer_list>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using hgl_std::LineError;
using hgl_std::LineReader;
using namespace std::string_view_literals;

namespace {

using Lines = std::vector<std::string>;

int failures = 0;

#define CHECK(condition)                                                          \
    do {                                                                          \
        if (!(condition)) {                                                       \
            std::fprintf(stderr, "%s:%d: %s: failed: %s\n", __FILE__, __LINE__,   \
                         __func__, #condition);                                   \
            ++failures;                                                           \
        }                                                                         \
    } while (false)

// A reader and every line it has given.
struct Fed {
    LineReader reader;
    Lines lines;

    explicit Fed(std::size_t max_line = 64) : reader(max_line) {}

    LineError feed(std::string_view bytes) {
        return reader.feed(bytes, [this](std::string&& line) { lines.push_back(std::move(line)); });
    }
    LineError finish() {
        return reader.finish([this](std::string&& line) { lines.push_back(std::move(line)); });
    }
};

struct Outcome {
    Lines lines;
    LineError error;
    bool operator==(const Outcome&) const = default;
};

Outcome read(std::initializer_list<std::string_view> pieces, std::size_t max_line = 64,
             bool end = false) {
    Fed fed(max_line);
    LineError error = LineError::none;
    for (const auto piece : pieces) error = fed.feed(piece);
    if (end) error = fed.finish();
    return {fed.lines, error};
}

void rule_1_a_line_ends_at_lf() {
    CHECK((read({"a\nb\n"}) == Outcome{{"a", "b"}, LineError::none}));
    CHECK((read({"a\r\n", "\n", "b"}, 64, true) == Outcome{{"a", "", "b"}, LineError::none}));
    CHECK((read({"a\rb\n"}) == Outcome{{"a\rb"}, LineError::none}));
    CHECK((read({"a\r\r\n"}) == Outcome{{"a\r"}, LineError::none}));
    CHECK((read({"\xEF\xBB\xBF" "a\n"}) == Outcome{{"\xEF\xBB\xBF" "a"}, LineError::none}));
    CHECK((read({"a\0b\n"sv}) == Outcome{{std::string("a\0b", 3)}, LineError::none}));
}

void rule_2_bytes_are_divided_anywhere() {
    CHECK((read({"a\r", "\n"}) == Outcome{{"a"}, LineError::none}));
    CHECK((read({"\xC3", "\xA9", "\n"}) == Outcome{{"\xC3\xA9"}, LineError::none}));
    CHECK((read({"a\n", "", "b\n"}) == Outcome{{"a", "b"}, LineError::none}));

    // Every division of one text into two pieces, and into single bytes, gives what
    // the whole gives: through a line end, a character, and each error.
    const std::string_view texts[] = {
        "ab\r\n\r\n\xE2\x82\xAC\n\xF0\x9F\x99\x82x\rtail\r",
        "ok\n\xFF\nb\n",
        "ok\nabcd\r\nabcde\nb\n",
        "ok\nabcd\rx\n",
        "ok\nabcd\r",
    };
    for (const auto text : texts) {
        for (const bool end : {false, true}) {
            const std::size_t max_line = text.starts_with("ok") ? 4 : 64;
            const Outcome whole = read({text}, max_line, end);
            for (std::size_t at = 0; at <= text.size(); ++at) {
                CHECK(read({text.substr(0, at), text.substr(at)}, max_line, end) == whole);
            }
            Fed fed(max_line);
            LineError error = LineError::none;
            for (std::size_t at = 0; at < text.size(); ++at) error = fed.feed(text.substr(at, 1));
            if (end) error = fed.finish();
            CHECK((Outcome{fed.lines, error} == whole));
        }
    }
}

void rule_3_a_line_is_utf8() {
    CHECK((read({"a\n\xFF\nb\n"}) == Outcome{{"a"}, LineError::encoding}));

    // The first and last value of each length, and each side of the surrogates.
    for (const std::string_view text :
         {"\0"sv, "\x7F"sv, "\xC2\x80"sv, "\xDF\xBF"sv, "\xE0\xA0\x80"sv, "\xED\x9F\xBF"sv,
          "\xEE\x80\x80"sv, "\xEF\xBF\xBF"sv, "\xF0\x90\x80\x80"sv, "\xF4\x8F\xBF\xBF"sv}) {
        Fed fed;
        CHECK(fed.feed(text) == LineError::none);
        CHECK(fed.feed("\n") == LineError::none);
        CHECK((fed.lines == Lines{std::string(text)}));
    }

    for (const std::string_view text : {
             "\xC0\xAF"sv, "\xC1\xBF"sv, "\xE0\x9F\xBF"sv, "\xF0\x8F\xBF\xBF"sv,  // overlong
             "\xED\xA0\x80"sv, "\xED\xBF\xBF"sv,                                  // surrogates
             "\xF4\x90\x80\x80"sv, "\xF5\x80\x80\x80"sv,                          // above U+10FFFF
             "\x80"sv, "\xBF"sv, "\xFE"sv, "\xFF"sv,                              // no lead byte
             "\xC3"sv, "\xE2\x82"sv, "\xF0\x9F\x99"sv,                            // cut short
             "\xC3("sv, "\xE2\x82("sv, "\xF0\x9F\x99\xC0"sv,                      // bad continuation
         }) {
        Fed fed;
        fed.feed(text);
        CHECK(fed.feed("\n") == LineError::encoding);
        CHECK(fed.lines.empty());

        Fed ended;
        ended.feed(text);
        CHECK(ended.finish() == LineError::encoding);
        CHECK(ended.lines.empty());
    }
}

void rule_4_a_line_has_a_limit() {
    CHECK((read({"abcd\n"}, 4) == Outcome{{"abcd"}, LineError::none}));
    CHECK((read({"abcd\r\n"}, 4) == Outcome{{"abcd"}, LineError::none}));
    CHECK((read({"abcd\r", "\n"}, 4) == Outcome{{"abcd"}, LineError::none}));
    CHECK((read({"abcde"}, 4) == Outcome{{}, LineError::line_length}));
    CHECK((read({"ab", "cd", "e"}, 4) == Outcome{{}, LineError::line_length}));
    CHECK((read({"abcde\n"}, 4) == Outcome{{}, LineError::line_length}));
    CHECK((read({"abcde\r\n"}, 4) == Outcome{{}, LineError::line_length}));
    // The CR held past the limit turns out to be no line end.
    CHECK((read({"abcd\r", "x"}, 4) == Outcome{{}, LineError::line_length}));
    CHECK((read({"abcd\r", "\r"}, 4) == Outcome{{}, LineError::line_length}));
    // Bytes are counted, not characters.
    CHECK((read({"\xC3\xA9\xC3\xA9\n"}, 4) == Outcome{{"\xC3\xA9\xC3\xA9"}, LineError::none}));
    CHECK((read({"\xC3\xA9\xC3\xA9x"}, 4) == Outcome{{}, LineError::line_length}));
    CHECK((read({"\n\r\n"}, 0) == Outcome{{"", ""}, LineError::none}));
    CHECK((read({"a"}, 0) == Outcome{{}, LineError::line_length}));
    CHECK((read({"a\n"}, static_cast<std::size_t>(-1)) == Outcome{{"a"}, LineError::none}));
}

void rule_5_an_error_ends_the_lines() {
    for (const auto& [bytes, error] : {std::pair{"a\n\xFF\nb\n"sv, LineError::encoding},
                                       std::pair{"a\nabcde\nb\n"sv, LineError::line_length}}) {
        Fed fed(4);
        CHECK(fed.feed(bytes) == error);
        CHECK((fed.lines == Lines{"a"}));
        CHECK(fed.feed("c\n") == error);
        CHECK(fed.feed("") == error);
        CHECK(fed.finish() == error);
        CHECK(fed.finish() == error);
        CHECK((fed.lines == Lines{"a"}));
    }
}

void rule_6_finish_gives_the_unfinished_text() {
    Fed empty;
    CHECK(empty.finish() == LineError::none);
    CHECK(empty.lines.empty());

    CHECK((read({"b\r"}, 64, true) == Outcome{{"b\r"}, LineError::none}));
    CHECK((read({"a\n"}, 64, true) == Outcome{{"a"}, LineError::none}));
    CHECK((read({"abc\r"}, 4, true) == Outcome{{"abc\r"}, LineError::none}));
    CHECK((read({"abcd\r"}, 4, true) == Outcome{{}, LineError::line_length}));

    Fed twice;
    twice.feed("b");
    CHECK(twice.finish() == LineError::none);
    CHECK(twice.finish() == LineError::none);
    CHECK((twice.lines == Lines{"b"}));
}

// Whether only more bytes can tell if the unfinished text is right.
void the_unfinished_text_may_end_inside_a_character() {
    const std::pair<const char*, bool> cases[] = {
        {"", false},          {"a", false},          {"\xC3\xA9", false}, {"\xC3", true},
        {"a\xE2\x82", true},  {"\xF0\x9F\x98", true}, {"\xFF", false},
        {"\xFF\xC3", false},  {"\xC3\n", false},     {"a\n\xC3", true},
    };
    for (const auto& [bytes, divided] : cases) {
        Fed fed;
        fed.feed(bytes);
        CHECK(fed.reader.divided() == divided);
    }
}

void rule_7_reset_starts_a_line() {
    Fed fed;
    fed.feed("10");
    fed.reader.reset();
    CHECK(fed.feed("7\n") == LineError::none);
    CHECK((fed.lines == Lines{"7"}));

    Fed held;
    held.feed("10\r");
    held.reader.reset();
    CHECK(held.feed("\n") == LineError::none);
    CHECK((held.lines == Lines{""}));

    Fed failed;
    CHECK(failed.feed("\xFF\n") == LineError::encoding);
    failed.reader.reset();
    CHECK(failed.feed("7\n") == LineError::none);
    CHECK(failed.finish() == LineError::none);
    CHECK((failed.lines == Lines{"7"}));
}

// The excerpt of the error that `bytes` give, the same however they are divided.
std::string excerpt(std::string_view bytes, std::size_t max_line = 1000) {
    Fed whole(max_line);
    CHECK(whole.feed(bytes) != LineError::none);
    Fed divided(max_line);
    for (std::size_t at = 0; at < bytes.size(); ++at) divided.feed(bytes.substr(at, 1));
    CHECK(whole.reader.excerpt() == divided.reader.excerpt());
    return whole.reader.excerpt();
}

void rule_8_an_error_has_an_excerpt() {
    CHECK(excerpt("a\nb\xC3\xA9\xFF" "c\xE2\x82\n") == "b\xC3\xA9\\xFFc\\xE2\\x82");
    // Around the wrong byte, and no character is divided: 99 bytes stand before it here.
    const std::string many(300, 'a');
    std::string line = many + "\xC3\xA9" + std::string(99, 'b') + "\xFF" + many;
    CHECK(excerpt(line + "\n") == "..." + std::string(99, 'b') + "\\xFF" + std::string(100, 'a') + "...");
    line = "\xFF" + std::string(198, 'a') + "\xC3\xA9";
    CHECK(excerpt(line + "\n") == "\\xFF" + std::string(198, 'a') + "...");

    // The start of a line that is too long: at most one byte more than the limit.
    CHECK(excerpt("abcdef\n", 3) == "abcd");
    CHECK(excerpt("\xE2\x82\xAC\n", 1).empty());
    CHECK(excerpt("a\xFF" "bc", 2) == "a\\xFFb");
    // At the cut, a byte that can start no character is shown, and so is a start that the
    // next byte has made wrong. Only the right start of a character is left out.
    CHECK(excerpt("\xFF\n", 0) == "\\xFF");
    for (const auto& [bytes, shown] : std::vector<std::pair<std::string, std::string>>{
             {"\xF5", "\\xF5"}, {"\xC1", "\\xC1"}, {"\x80", "\\x80"}, {"\xE0\x80", "\\xE0\\x80"},
             {"\xED\xA0", "\\xED\\xA0"}, {"\xF4\x90", "\\xF4\\x90"}, {"\xF0\x9F\xFF", "\\xF0\\x9F\\xFF"},
             {"\xC3", ""}, {"\xE0\xA0", ""}, {"\xF0\x9F\x98", ""}}) {
        CHECK(excerpt("a" + bytes + "b\n", bytes.size()) == "a" + shown);
    }
    CHECK(excerpt(many, 250) == std::string(200, 'a'));
    CHECK(excerpt(std::string(199, 'a') + "\xC3\xA9" + many, 250) == std::string(199, 'a'));

    Fed fed;
    fed.feed("\xFF\n");
    fed.reader.reset();
    CHECK(fed.reader.excerpt().empty());
}

void many_lines_come_in_order() {
    std::string bytes;
    Lines expected;
    for (int at = 0; at < 100'000; ++at) {
        expected.push_back(std::to_string(at));
        bytes += expected.back();
        bytes += '\n';
    }
    Fed fed;
    CHECK(fed.feed(bytes) == LineError::none);
    CHECK(fed.lines == expected);
}

}  // namespace

int main() {
    rule_1_a_line_ends_at_lf();
    rule_2_bytes_are_divided_anywhere();
    rule_3_a_line_is_utf8();
    rule_4_a_line_has_a_limit();
    rule_5_an_error_ends_the_lines();
    rule_6_finish_gives_the_unfinished_text();
    the_unfinished_text_may_end_inside_a_character();
    rule_7_reset_starts_a_line();
    rule_8_an_error_has_an_excerpt();
    many_lines_come_in_order();
    if (failures != 0) {
        std::fprintf(stderr, "line_reader: %d checks failed\n", failures);
        return 1;
    }
    std::puts("line_reader: all checks passed");
    return 0;
}
