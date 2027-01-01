#include "std/csv_line.hpp"

#include <cstddef>
#include <utility>

namespace hgl_std {
namespace csv_detail {

// A message repeats at most this many bytes of a text, so that it stays readable.
constexpr std::size_t shown_bytes = 200;

inline std::string shown(std::string_view text) {
    if (text.size() <= shown_bytes) return std::string(text);
    std::size_t end = shown_bytes;
    while (end > 0 && (static_cast<unsigned char>(text[end]) & 0xC0) == 0x80) --end;
    return std::string(text.substr(0, end)) + "...";
}

inline CsvFields refused(std::size_t field, const char* what, std::string_view text, std::string_view line) {
    return {{}, "field " + std::to_string(field) + what + ": " + shown(text) + " (line: " + shown(line) + ")"};
}

}  // namespace csv_detail

CsvFields split_csv(std::string_view line, std::string_view separator, std::string_view quote) {
    CsvFields found;
    std::size_t at = 0;
    while (true) {
        if (!line.substr(at).starts_with(quote)) {
            const auto end = line.find(separator, at);
            found.fields.emplace_back(line.substr(at, end == std::string_view::npos ? end : end - at));
            if (end == std::string_view::npos) return found;
            at = end + separator.size();
            continue;
        }
        const std::size_t begin = at;
        std::string field;
        at += quote.size();
        while (true) {
            const auto next = line.find(quote, at);
            if (next == std::string_view::npos) {
                return csv_detail::refused(found.fields.size() + 1, " has a quote that does not close",
                                           line.substr(begin), line);
            }
            field.append(line.substr(at, next - at));
            at = next + quote.size();
            if (!line.substr(at).starts_with(quote)) break;
            field.append(quote);
            at += quote.size();
        }
        if (at < line.size() && !line.substr(at).starts_with(separator)) {
            const auto end = line.find(separator, at);
            return csv_detail::refused(found.fields.size() + 1, " has text after its closing quote",
                                       line.substr(begin, end == std::string_view::npos ? end : end - begin), line);
        }
        found.fields.push_back(std::move(field));
        if (at == line.size()) return found;
        at += separator.size();
    }
}

void append_csv(std::string& line, std::string_view field, std::string_view separator, std::string_view quote) {
    const auto holds = [field](std::string_view text) { return field.find(text) != std::string_view::npos; };
    if (!holds(separator) && !holds(quote) && !holds("\r") && !holds("\n")) {
        line.append(field);
        return;
    }
    line.append(quote);
    for (std::size_t at = 0;;) {
        const auto next = field.find(quote, at);
        if (next == std::string_view::npos) {
            line.append(field.substr(at));
            break;
        }
        line.append(field.substr(at, next - at)).append(quote).append(quote);
        at = next + quote.size();
    }
    line.append(quote);
}

}  // namespace hgl_std
