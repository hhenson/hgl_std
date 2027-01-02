#include "std/file_reader.hpp"

#include "std/line_reader.hpp"

#include <algorithm>
#include <cerrno>
#include <condition_variable>
#include <mutex>
#include <optional>
#include <string_view>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

namespace hgl_std {
// Named, because file.cpp includes this file: a class of an unnamed namespace in a
// member of FileReader::Run would then be warned of (-Wsubobject-linkage).
namespace file_detail {

// An open file, closed with its object.
class File {
public:
    File() = default;
    explicit File(int descriptor) : descriptor_(descriptor) {}
    File(File&& other) noexcept : descriptor_(std::exchange(other.descriptor_, -1)) {}
    File& operator=(File&& other) noexcept {
        std::swap(descriptor_, other.descriptor_);
        return *this;
    }
    ~File() {
        if (descriptor_ >= 0) ::close(descriptor_);
    }

    explicit operator bool() const { return descriptor_ >= 0; }
    int descriptor() const { return descriptor_; }

private:
    int descriptor_ = -1;
};

bool same_time(const timespec& left, const timespec& right) {
    return left.tv_sec == right.tv_sec && left.tv_nsec == right.tv_nsec;
}

// Whether a file's modification time is the same in two looks. A write or a cut changes it,
// but not within one tick of the file's clock. A change of the permissions alone does not.
bool same_modification(const struct stat& left, const struct stat& right) {
#ifdef __APPLE__
    return same_time(left.st_mtimespec, right.st_mtimespec);
#else
    return same_time(left.st_mtim, right.st_mtim);
#endif
}

// Whether a file's size, modification time and status-change time are the same in two looks.
// A write changes the times, also where the file is cut to its old size afterwards, but not
// within one tick of the file's clock. A change of the permissions alone shows too.
bool untouched(const struct stat& left, const struct stat& right) {
#ifdef __APPLE__
    const bool same_status = same_time(left.st_ctimespec, right.st_ctimespec);
#else
    const bool same_status = same_time(left.st_ctim, right.st_ctim);
#endif
    return left.st_size == right.st_size && same_modification(left, right) && same_status;
}

// A file that is open keeps its number, so no other file has it meanwhile.
bool same_file(const struct stat& left, const struct stat& right) {
    return left.st_dev == right.st_dev && left.st_ino == right.st_ino;
}

FileFailure failure(const char* code, std::string message) { return {code, std::move(message)}; }

FileFailure system_failure(const char* code, const std::string& what, int error) {
    return failure(code, what + ": " + std::generic_category().message(error));
}

}  // namespace file_detail

using namespace file_detail;

struct FileReader::Run {
    Run(FileReaderOptions given, FileOutput& to)
        : options(std::move(given)), output(to), lines(options.max_line_length) {}

    const FileReaderOptions options;
    FileOutput& output;

    std::mutex mutex;
    std::condition_variable wake;
    bool stopping = false;  // under `mutex`
    std::thread thread;

    // The thread's own.
    LineReader lines;
    std::vector<char> buffer;
    File file;
    File next_file;                // replacement held open while draining `file`
    std::uint64_t most = 0;        // the largest size that the system has told of `file`
    std::uint64_t offset = 0;      // how far `file` has been read
    struct stat start{};           // of `file`, as it was opened or last rewound
    std::string tail;              // the last bytes read of a file that is followed
    bool cut_off = false;          // a file that is read once ended before all was read
    std::uint64_t line_count = 0;  // the complete lines of `file` so far

    // Each step below gives false where the reader is done: it has failed, and has said
    // so, or it was stopped.

    bool stopped() {
        const std::lock_guard lock(mutex);
        return stopping;
    }

    bool wait() {
        std::unique_lock lock(mutex);
        return !wake.wait_for(lock, options.look_every, [this] { return stopping; });
    }

    void event(FileEvent what) {
        if (options.on_event) options.on_event(what, offset);
    }

    void close() {
        next_file = File();
        if (!file) return;
        file = File();
        event(FileEvent::closed);
    }

    // The files are released before the failure is given: a reset may start the reader
    // again as soon as it is.
    bool fail(const FileFailure& what) {
        close();
        if (!stopped()) output.failed(what);
        return false;
    }

    // What the name leads to: a file, or why it cannot be read. Neither where no file has
    // the name and the reader follows (STDFILE-7).
    struct Opened {
        File file;
        std::optional<FileFailure> error;
        struct stat found{};  // of `file`, as it was opened
    };

    Opened open_name() const {
        const std::string what = "cannot open " + options.file_name;
        // An empty name can never name a file, and the system reads a name up to its
        // first NUL, which would be another file's.
        if (options.file_name.empty() || options.file_name.find('\0') != std::string::npos) {
            return {File(), system_failure("std.file.open", what, EINVAL)};
        }
        // Without O_NONBLOCK, the open of a pipe waits for a writer.
        int descriptor = -1;
        do {
            descriptor = ::open(options.file_name.c_str(), O_RDONLY | O_CLOEXEC | O_NONBLOCK);
        } while (descriptor < 0 && errno == EINTR);
        if (descriptor < 0) {
            if (errno == ENOENT && options.follow) return {};
            return {File(), system_failure("std.file.open", what, errno)};
        }
        File opened(descriptor);
        struct stat found{};
        if (::fstat(descriptor, &found) != 0) {
            return {File(), system_failure("std.file.open", what, errno)};
        }
        if (!S_ISREG(found.st_mode)) {
            return {File(), failure("std.file.open", what + ": it is not a regular file")};
        }
        return {std::move(opened), std::nullopt, found};
    }

    // Takes a file to be read from byte zero. No text of another file is before it.
    void begin(File&& next, const struct stat& found) {
        file = std::move(next);
        most = static_cast<std::uint64_t>(found.st_size);
        start = found;
        restart();
        event(FileEvent::opened);
    }

    void restart() {
        lines.reset();
        tail.clear();
        cut_off = false;
        offset = 0;
        line_count = 0;
    }

    void give(std::string&& text) {
        ++line_count;
        if (!stopped()) output.line(std::move(text));
    }

    bool check(LineError error) {
        const auto line = [this] {
            return "line " + std::to_string(line_count + 1) + " of " + options.file_name;
        };
        switch (error) {
        case LineError::none:
            return true;
        case LineError::encoding:
            return fail(failure("std.file.encoding", line() + " is not UTF-8: " + lines.excerpt()));
        case LineError::line_length:
            return fail(failure("std.file.line_length",
                                line() + " is longer than " +
                                    std::to_string(options.max_line_length) +
                                    " bytes and starts with: " + lines.excerpt()));
        }
        return true;
    }

    bool read_failed(int error) {
        return fail(system_failure("std.file.read", "cannot read " + options.file_name, error));
    }

    static constexpr std::size_t tail_size = 256;

    void keep_tail(std::string_view bytes) {
        tail.append(bytes.substr(bytes.size() - std::min(bytes.size(), tail_size)));
        if (tail.size() > tail_size) tail.erase(0, tail.size() - tail_size);
    }

    // Whether the last bytes read are still where they were. Nothing where a read fails.
    std::optional<bool> tail_is_there() const {
        std::string found(tail.size(), '\0');
        std::size_t have = 0;
        while (have < found.size()) {
            const auto count = ::pread(file.descriptor(), found.data() + have, found.size() - have,
                                       static_cast<off_t>(offset - found.size() + have));
            if (count < 0 && errno == EINTR) continue;
            if (count < 0) return std::nullopt;
            if (count == 0) return false;
            have += static_cast<std::size_t>(count);
        }
        return found == tail;
    }

    enum class Size { unchanged, rewound, failed };

    Size check_size(const struct stat& now, Opened* pending = nullptr) {
        const auto size = static_cast<std::uint64_t>(now.st_size);
        const bool fell = size < most;
        most = std::max(most, size);
        if (size >= offset) return Size::unchanged;
        const auto failed = [&](int error) {
            if (pending) *pending = {};
            read_failed(error);
            return Size::failed;
        };
        if (options.on_short) options.on_short(file.descriptor());
        if (fell) return rewind(now);  // the cut was seen, whatever was written since
        // Some filesystems report a size that is no count of bytes, such as zero in /proc and
        // in some of FUSE. Such a size does not fall. There the last byte read is still there,
        // and the size is too small before and after that look. Where a file was cut and has
        // grown again past it, the size has grown too, so a later append does not hide the cut.
        // It may be cut once more before the second look. Then its modification time is new,
        // and other text is where the last bytes were. Each alone is no sign of a cut: a file
        // of /proc can have new text at each read, and one that tells no size can grow. Only
        // the modification time counts, not the status-change time: a metadata change such as
        // chmod must not restart a generated file, at the cost of missing a rewrite that
        // restores the old modification time (STDFILE-6).
        char byte;
        ssize_t count;
        do {
            count = ::pread(file.descriptor(), &byte, 1, static_cast<off_t>(offset - 1));
        } while (count < 0 && errno == EINTR);
        if (count < 0) return failed(errno);
        if (count > 0) {
            struct stat after{};
            if (::fstat(file.descriptor(), &after) != 0) return failed(errno);
            // This look counts as the first does: a size that fell since is a cut.
            const auto later = static_cast<std::uint64_t>(after.st_size);
            if (later < offset && later >= most) {
                const auto same = same_modification(start, after) ? true : tail_is_there();
                if (!same) return failed(errno);
                if (*same) {
                    most = later;
                    return Size::unchanged;
                }
            }
            return rewind(after);
        }
        return rewind(now);
    }

    Size rewind(const struct stat& now) {
        most = static_cast<std::uint64_t>(now.st_size);
        start = now;
        restart();
        event(FileEvent::rewound);
        return Size::rewound;
    }

    // Reads until the file has no more. A file that is followed and is shorter than what
    // was read is read again from byte zero (STDFILE-6).
    // One that is read once ends at the size it had when it was opened: one that grows
    // faster than it is read would have no end (STDFILE-3). Bytes past that size count only
    // where the size is no count of them, such as zero in /proc and in some of FUSE: after
    // each such read the file still has to look untouched. Up to that size, a file that is now
    // smaller than it was has been cut, and what was read may have been added since. So a
    // writer whose change shows ends the read, and the bytes of that read are dropped.
    bool read_to_end() {
        while (!stopped()) {
            const bool once = !options.follow;
            const auto end = static_cast<std::uint64_t>(start.st_size);
            const bool past = once && offset >= end;
            std::size_t wanted = buffer.size();
            if (once && !past) {
                wanted = static_cast<std::size_t>(std::min<std::uint64_t>(wanted, end - offset));
            }
            const auto count = ::pread(file.descriptor(), buffer.data(), wanted,
                                       static_cast<off_t>(offset));
            if (count < 0) {
                if (errno == EINTR) continue;
                return read_failed(errno);
            }
            // Looked at here, and minded once the lines are given (STDFILE-8): a write that
            // comes meanwhile may hide that the file was cut.
            struct stat now{};
            int error = 0;
            if ((count > 0 || !past) && ::fstat(file.descriptor(), &now) != 0) error = errno;
            // Bytes past the size of the opening count only after a look.
            if (error != 0 && (count == 0 || past)) return read_failed(error);
            if (once && error == 0 && (count > 0 || !past) &&
                (past ? !untouched(start, now) : now.st_size < start.st_size)) {
                cut_off = true;
                event(FileEvent::end);
                return !stopped();
            }
            if (count > 0) {
                offset += static_cast<std::uint64_t>(count);
                const std::string_view bytes(buffer.data(), static_cast<std::size_t>(count));
                if (options.follow) keep_tail(bytes);
                if (!check(lines.feed(bytes, [this](std::string&& text) { give(std::move(text)); })))
                    return false;
                if (stopped()) return false;
                if (error != 0) return read_failed(error);
                if (options.follow && check_size(now) == Size::failed) return false;
                continue;
            }
            if (options.follow) {
                const auto size = check_size(now);
                if (size == Size::failed) return false;
                if (size == Size::rewound) continue;
            }
            event(FileEvent::end);
            return !stopped();
        }
        return false;
    }

    // The other file that has the name now, or why it cannot be read. Neither while the
    // open file has the name, or none has: the open one is kept. Each look that is at the
    // open file, also by its name, minds its size: by the next read, a late write may hide
    // that the file was cut. Gives nothing where reading the open file failed or stopped.
    std::optional<Opened> replacement() {
        struct stat open{};
        struct stat named{};
        if (::fstat(file.descriptor(), &open) != 0) {
            read_failed(errno);
            return std::nullopt;
        }
        if (check_size(open) == Size::failed) return std::nullopt;
        if (stopped()) return std::nullopt;
        if (::stat(options.file_name.c_str(), &named) == 0 && same_file(named, open)) {
            if (check_size(named) == Size::failed) return std::nullopt;
            return Opened{};
        }
        Opened next = open_name();
        // It may have been cut and renamed since the first look.
        if (::fstat(file.descriptor(), &open) != 0) {
            const int error = errno;
            next = {};
            read_failed(error);
            return std::nullopt;
        }
        if (check_size(open, &next) == Size::failed) return std::nullopt;
        if (stopped()) return std::nullopt;
        // The name may have come back to the open file between the two looks.
        if (next.file && same_file(next.found, open)) {
            if (check_size(next.found, &next) == Size::failed) return std::nullopt;
            return Opened{};
        }
        return next;
    }

    // The first file of the name. Following waits for one (STDFILE-7).
    bool open_first() {
        bool waiting = false;
        while (!stopped()) {
            Opened first = open_name();
            if (first.error) return fail(*first.error);
            if (first.file) {
                if (stopped()) return false;
                begin(std::move(first.file), first.found);
                if (stopped()) return false;
                output.status(FileStatus::connected);
                return true;
            }
            if (stopped()) return false;
            if (!waiting) output.status(FileStatus::connecting);
            waiting = true;
            event(FileEvent::absent);
            if (!wait()) return false;
        }
        return false;
    }

    void read_once() {
        if (!read_to_end()) return;
        // Text with no LF is a last line where the file ends. Where the read was cut off it
        // may be a part of one, and is dropped. At the size of the opening it is the last
        // line that the file had then, unless that size divides a character: then it was no
        // count of the bytes.
        if (cut_off && (offset != static_cast<std::uint64_t>(start.st_size) || lines.divided())) {
            lines.reset();
        }
        if (!check(lines.finish([this](std::string&& text) { give(std::move(text)); }))) return;
        close();
        if (stopped()) return;
        output.end();
        if (stopped()) return;
        output.status(FileStatus::not_connected);
    }

    void follow() {
        while (read_to_end()) {
            // Held open from here, so that it is read even where a third file takes the
            // name during the last read of the old one.
            auto next = replacement();
            if (!next) return;
            if (next->file || next->error) {
                next_file = std::move(next->file);
                event(FileEvent::replaced);
                if (!read_to_end()) return;
                if (next->error) {
                    fail(*next->error);
                    return;
                }
                File ready = std::move(next_file);
                close();
                begin(std::move(ready), next->found);
                continue;
            }
            if (!wait()) return;
        }
    }

    void read() {
        restart();
        buffer.resize(std::max<std::size_t>(options.read_size, 1));
        if (open_first()) {
            if (options.follow) {
                follow();
            } else {
                read_once();
            }
        }
        close();
    }
};

FileReader::FileReader(FileReaderOptions options, FileOutput& output)
    : run_(std::make_unique<Run>(std::move(options), output)) {}

FileReader::~FileReader() {
    stop();
    if (run_->thread.joinable()) run_->thread.join();
}

void FileReader::read_here(FileReaderOptions options, FileOutput& output) {
    options.follow = false;
    Run(std::move(options), output).read();
}

void FileReader::start() {
    if (run_->thread.joinable()) run_->thread.join();
    run_->stopping = false;  // no other thread is there to read it
    run_->thread = std::thread([run = run_.get()] { run->read(); });
}

void FileReader::stop() {
    {
        const std::lock_guard lock(run_->mutex);
        run_->stopping = true;
    }
    run_->wake.notify_all();
}

}  // namespace hgl_std
