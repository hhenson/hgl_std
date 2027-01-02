// Bytes to lines of text, for the provider of std.file (hgl_std#45).
// Written by hand: no module is called std.line_reader, so `hgl prepare` writes no
// header of this name. It does no input or output and uses no header of hgraph.
// Every definition is here and `inline`: a provider is one source file for each module,
// so another provider in the program can share this reader.
#pragma once

#include <cstddef>
#include <functional>
#include <string>
#include <string_view>
#include <utility>

namespace hgl_std {

enum class LineError { none, encoding, line_length };

// A line ends at LF. The LF is removed, and one CR directly before it; nothing else
// is, so a byte-order mark stays. A blank line is an empty text.
//
// An error is given after every complete line before it. After it the reader gives no
// more lines, and each later call returns the same error, until `reset`.
//
// `line` must not call the reader that calls it.
class LineReader {
public:
    // `max_line_length` is the longest line in bytes, its line end not counted.
    explicit LineReader(std::size_t max_line_length);

    // Takes bytes as they arrive, divided anywhere, and calls `line` once for each
    // complete line, in order. A line that is not valid UTF-8 gives `encoding`. A line
    // longer than `max_line_length` gives `line_length` as soon as the unfinished text
    // passes the limit, so the reader never holds more than that many bytes and one CR.
    LineError feed(std::string_view bytes, const std::function<void(std::string&&)>& line);

    // The source has ended. Unfinished text is given as a last line, checked as any
    // line is; a CR at its end stays, because no LF follows.
    LineError finish(const std::function<void(std::string&&)>& line);

    // Whether the unfinished text is UTF-8 but for a character at its end that is right as
    // far as it goes.
    bool divided() const;

    // What the line of the last error holds, as UTF-8: around the first wrong byte for
    // `encoding`, and its start for `line_length`. Empty without an error.
    const std::string& excerpt() const { return excerpt_; }

    // Drops unfinished text and any error. The next byte starts a line. For a new file
    // under the name, or a file that became shorter.
    void reset();

private:
    LineError fail(LineError error, std::string&& excerpt);
    LineError too_long(std::string_view rest);
    LineError give(const std::function<void(std::string&&)>& line);

    std::size_t max_line_length_;
    std::string unfinished_;
    LineError error_ = LineError::none;
    std::string excerpt_;
};

namespace detail {

// The bytes of the character at `at`, or 0 where no whole one is there. Well-formed UTF-8
// as Unicode defines it: no overlong form, no surrogate, nothing above U+10FFFF. The lead
// byte fixes the length and the range of the second byte. `divided` is set where `text`
// ends inside a character that is right as far as it goes.
inline std::size_t character_size(std::string_view text, std::size_t at, bool* divided = nullptr) {
    const auto lead = static_cast<unsigned char>(text[at]);
    if (lead < 0x80) return 1;
    std::size_t length = 0;
    unsigned char low = 0x80;
    unsigned char high = 0xBF;
    if (lead >= 0xC2 && lead <= 0xDF) {
        length = 2;
    } else if (lead >= 0xE0 && lead <= 0xEF) {
        length = 3;
        if (lead == 0xE0) low = 0xA0;   // overlong
        if (lead == 0xED) high = 0x9F;  // surrogates
    } else if (lead >= 0xF0 && lead <= 0xF4) {
        length = 4;
        if (lead == 0xF0) low = 0x90;   // overlong
        if (lead == 0xF4) high = 0x8F;  // above U+10FFFF
    } else {
        return 0;  // a continuation byte, C0, C1, or F5 and above
    }
    for (std::size_t next = at + 1; next < at + length; ++next) {
        if (next == text.size()) {
            if (divided != nullptr) *divided = true;
            return 0;
        }
        const auto byte = static_cast<unsigned char>(text[next]);
        if (byte < low || byte > high) return 0;
        low = 0x80;  // the range of each byte after the second
        high = 0xBF;
    }
    return length;
}

// Where the first byte that is not UTF-8 is, or the size of `text`.
inline std::size_t valid_size(std::string_view text) {
    std::size_t at = 0;
    while (at < text.size()) {
        const auto size = character_size(text, at);
        if (size == 0) break;
        at += size;
    }
    return at;
}

// A message repeats at most this many bytes of a line (STDFILE-8).
constexpr std::size_t excerpt_bytes = 200;

// The bytes of `text` from `begin` up to `end`, as UTF-8: a byte that is not is written
// `\xFF`. A character that `end` divides is left out.
inline std::string escaped(std::string_view text, std::size_t begin, std::size_t end) {
    constexpr char digits[] = "0123456789ABCDEF";
    std::string shown;
    while (begin < end) {
        const auto size = character_size(text, begin);
        if (size > end - begin) break;
        if (size == 0) {
            const auto byte = static_cast<unsigned char>(text[begin++]);
            shown.append("\\x").append(1, digits[byte >> 4]).append(1, digits[byte & 0xF]);
            continue;
        }
        shown.append(text.substr(begin, size));
        begin += size;
    }
    return shown;
}

// The size of `text` without the start of a character at its end: bytes that are UTF-8 as
// far as they go. A byte that can start none stays.
inline std::size_t undivided_size(std::string_view text) {
    for (std::size_t back = 1; back <= 3 && back <= text.size(); ++back) {
        bool divided = false;
        character_size(text, text.size() - back, &divided);
        if (divided) return text.size() - back;
    }
    return text.size();
}

// The part of a line around its first byte that is not UTF-8, at `bad`. Dots stand for
// what is left out.
inline std::string around(std::string_view text, std::size_t bad) {
    std::size_t begin = bad > excerpt_bytes / 2 ? bad - excerpt_bytes / 2 : 0;
    // All before `bad` is UTF-8, so this finds the start of a character.
    while (begin < bad && (static_cast<unsigned char>(text[begin]) & 0xC0) == 0x80) ++begin;
    const std::size_t end = text.size() - begin > excerpt_bytes ? begin + excerpt_bytes : text.size();
    return (begin > 0 ? "..." : "") + escaped(text, begin, end) + (end < text.size() ? "..." : "");
}

}  // namespace detail

inline LineReader::LineReader(std::size_t max_line_length) : max_line_length_(max_line_length) {}

inline LineError LineReader::feed(std::string_view bytes,
                                  const std::function<void(std::string&&)>& line) {
    while (error_ == LineError::none && !bytes.empty()) {
        const auto lf = bytes.find('\n');
        const bool ended = lf != std::string_view::npos;
        const auto part = bytes.substr(0, lf);
        bytes.remove_prefix(ended ? lf + 1 : bytes.size());

        // Measure before appending, so that no more than the limit is ever held. A CR
        // at the end may be half of a line end, so it does not count, yet or at all.
        const std::size_t size = unfinished_.size() + part.size();
        const bool cr = part.empty() ? unfinished_.ends_with('\r') : part.ends_with('\r');
        if (size - (cr ? 1 : 0) > max_line_length_) return too_long(part);
        unfinished_.append(part);

        if (ended) {
            if (cr) unfinished_.pop_back();
            give(line);
        }
    }
    return error_;
}

inline LineError LineReader::finish(const std::function<void(std::string&&)>& line) {
    if (error_ != LineError::none || unfinished_.empty()) return error_;
    // No LF follows, so a CR at the end is part of the line and counts.
    if (unfinished_.size() > max_line_length_) return too_long({});
    return give(line);
}

inline bool LineReader::divided() const {
    const auto valid = detail::valid_size(unfinished_);
    bool divided = false;
    if (valid < unfinished_.size()) detail::character_size(unfinished_, valid, &divided);
    return divided;
}

inline void LineReader::reset() {
    unfinished_.clear();
    error_ = LineError::none;
    excerpt_.clear();
}

inline LineError LineReader::fail(LineError error, std::string&& excerpt) {
    unfinished_.clear();
    error_ = error;
    excerpt_ = std::move(excerpt);
    return error_;
}

// `rest` is what has come of the line beside the unfinished text. One byte more than the
// limit is there however the bytes were divided, so the excerpt holds no more than that.
inline LineError LineReader::too_long(std::string_view rest) {
    const std::size_t size = max_line_length_ < detail::excerpt_bytes ? max_line_length_ + 1 : detail::excerpt_bytes;
    std::string start = unfinished_.substr(0, size);
    start.append(rest.substr(0, size - start.size()));
    start.resize(detail::undivided_size(start));
    return fail(LineError::line_length, detail::escaped(start, 0, start.size()));
}

inline LineError LineReader::give(const std::function<void(std::string&&)>& line) {
    const auto valid = detail::valid_size(unfinished_);
    if (valid < unfinished_.size()) return fail(LineError::encoding, detail::around(unfinished_, valid));
    // Taken out first: a `line` that throws leaves no unfinished text behind.
    line(std::exchange(unfinished_, std::string()));
    return error_;
}

}  // namespace hgl_std
