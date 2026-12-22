// Bytes to lines of text, for the providers of std.file and std.socket (hgl_std#45).
// Written by hand: no module is called std.line_reader, so `hgl prepare` writes no
// header of this name. It does no input or output and uses no header of hgraph.
#pragma once

#include <cstddef>
#include <functional>
#include <string>
#include <string_view>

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
    // `max_line` is the longest line in bytes, its line end not counted.
    explicit LineReader(std::size_t max_line);

    // Takes bytes as they arrive, divided anywhere, and calls `line` once for each
    // complete line, in order. A line that is not valid UTF-8 gives `encoding`. A line
    // longer than `max_line` gives `line_length` as soon as the unfinished text passes
    // the limit, so the reader never holds more than `max_line` bytes and one CR.
    LineError feed(std::string_view bytes, const std::function<void(std::string&&)>& line);

    // The source has ended. Unfinished text is given as a last line, checked as any
    // line is; a CR at its end stays, because no LF follows.
    LineError finish(const std::function<void(std::string&&)>& line);

    // Drops unfinished text and any error. The next byte starts a line. For a new file
    // under the name, or a file that became shorter.
    void reset();

private:
    LineError fail(LineError error);
    LineError give(const std::function<void(std::string&&)>& line);

    std::size_t max_line_;
    std::string unfinished_;
    LineError error_ = LineError::none;
};

}  // namespace hgl_std
