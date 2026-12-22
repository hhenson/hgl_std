#include "std/line_reader.hpp"

#include <utility>

namespace hgl_std {
namespace {

// Well-formed UTF-8 as Unicode defines it: no overlong form, no surrogate, nothing
// above U+10FFFF. The lead byte fixes the length and the range of the second byte.
bool valid_utf8(std::string_view text) {
    std::size_t at = 0;
    while (at < text.size()) {
        const auto lead = static_cast<unsigned char>(text[at]);
        if (lead < 0x80) {
            ++at;
            continue;
        }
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
            return false;  // a continuation byte, C0, C1, or F5 and above
        }
        if (text.size() - at < length) return false;
        const auto second = static_cast<unsigned char>(text[at + 1]);
        if (second < low || second > high) return false;
        for (std::size_t next = at + 2; next < at + length; ++next) {
            const auto byte = static_cast<unsigned char>(text[next]);
            if (byte < 0x80 || byte > 0xBF) return false;
        }
        at += length;
    }
    return true;
}

}  // namespace

LineReader::LineReader(std::size_t max_line) : max_line_(max_line) {}

LineError LineReader::feed(std::string_view bytes,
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
        if (size - (cr ? 1 : 0) > max_line_) return fail(LineError::line_length);
        unfinished_.append(part);

        if (ended) {
            if (cr) unfinished_.pop_back();
            give(line);
        }
    }
    return error_;
}

LineError LineReader::finish(const std::function<void(std::string&&)>& line) {
    if (error_ != LineError::none || unfinished_.empty()) return error_;
    // No LF follows, so a CR at the end is part of the line and counts.
    if (unfinished_.size() > max_line_) return fail(LineError::line_length);
    return give(line);
}

void LineReader::reset() {
    unfinished_.clear();
    error_ = LineError::none;
}

LineError LineReader::fail(LineError error) {
    unfinished_.clear();
    error_ = error;
    return error_;
}

LineError LineReader::give(const std::function<void(std::string&&)>& line) {
    if (!valid_utf8(unfinished_)) return fail(LineError::encoding);
    // Taken out first: a `line` that throws leaves no unfinished text behind.
    line(std::exchange(unfinished_, std::string()));
    return error_;
}

}  // namespace hgl_std
