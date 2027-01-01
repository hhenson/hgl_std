// Reads and follows a file of lines: what stands behind std.file's native adaptor
// `file_reader` (hgl_std#63). The rules STDFILE-2 to STDFILE-8, STDFILE-10 and
// STDFILE-12 are those of the page spec/file.md.
// Written by hand: no module is called std.file_reader, so `hgl prepare` writes no
// header of this name. It uses no header of hgraph, so its tests need only a compiler;
// file.cpp joins it to the connector.
#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>

namespace hgl_std {

enum class FileStatus { connecting, connected, not_connected };

struct FileFailure {
    std::string code;  // one of STDFILE-8's four
    std::string message;
};

// Where the reader is, for its tests. Each is given on the reader's thread, which goes
// on when the call returns: a test does to the file what comes next and returns.
enum class FileEvent {
    absent,    // following, and no file has the name yet: given at each look
    opened,    // a file is open, to be read from byte zero
    end,       // every byte the file has now is read, or had when it was opened where it
               // is read once: given at each look
    replaced,  // another file has the name, and the last read of the old one is to come
    rewound,   // the file is shorter than what was read: byte zero is next
    closed,    // the file is released
};

struct FileReaderOptions {
    std::string file_name;
    bool follow = false;
    std::size_t max_line_length = 1'048'576;  // in bytes, the line end not counted

    // How long to wait before looking again, when following finds nothing new.
    std::chrono::milliseconds look_every{100};
    // How many bytes to ask for in one read. Not zero.
    std::size_t read_size = 65'536;
    // For tests alone. The offset is how far the file has been read.
    std::function<void(FileEvent, std::uint64_t offset)> on_event;
    // For tests alone, just after observing a size below the read offset.
    std::function<void(int descriptor)> on_short;
};

// What the reader gives, all of it on its own thread.
class FileOutput {
public:
    virtual ~FileOutput() = default;
    // Waits until there is room for the line (STDFILE-10), or until the output is closed.
    virtual void line(std::string&& text) = 0;
    // The file was read once to its end (STDFILE-3). No line follows.
    virtual void end() = 0;
    // The reader has ended (STDFILE-8). Nothing follows, a status included.
    virtual void failed(const FileFailure& failure) = 0;
    virtual void status(FileStatus status) = 0;
};

class FileReader {
public:
    // Opens nothing and starts no thread. `output` outlives the reader.
    FileReader(FileReaderOptions options, FileOutput& output);
    // Stops, and waits for the thread. The output must not hold `line` back by then.
    ~FileReader();

    // Reads a file once, on the caller's thread, and returns when `output` has its end or
    // its failure. `options.follow` is not used. For std.file's `read_lines`.
    static void read_here(FileReaderOptions options, FileOutput& output);

    FileReader(const FileReader&) = delete;
    FileReader& operator=(const FileReader&) = delete;

    // Reads from byte zero, on a thread of its own. It may be called again once the
    // reader has failed or has been stopped: the thread before it is on its way out.
    void start();

    // Does not wait. The thread gives nothing more, but for a call already under way,
    // and releases the file.
    void stop();

private:
    struct Run;
    std::unique_ptr<Run> run_;
};

}  // namespace hgl_std
