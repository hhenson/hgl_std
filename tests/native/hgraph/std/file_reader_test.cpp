// Tests of hgl_std::FileReader (hgl_std#63): the ten scripted checks of hgl_std#39 and
// the rules STDFILE-2 to STDFILE-10 and STDFILE-12 of its page spec/file.md.
//
// Nothing here sleeps or reads a clock. The reader tells a test where it is, on its own
// thread, and waits for the answer. So a script does to the file what comes next, and
// the reader goes on from there. It looks again at once, with no wait between.
//
// Build and run from the repository's top, with a C++20 compiler and nothing else:
//   g++ -std=c++20 -I native/hgraph native/hgraph/std/file_reader.cpp
//       tests/native/hgraph/std/file_reader_test.cpp -o file_reader_test && ./file_reader_test
#include "std/file_reader.hpp"

#include <atomic>
#include <cerrno>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

using hgl_std::FileEvent;
using hgl_std::FileFailure;
using hgl_std::FileOutput;
using hgl_std::FileReader;
using hgl_std::FileReaderOptions;
using hgl_std::FileStatus;
using namespace std::string_literals;
namespace fs = std::filesystem;

#ifdef __linux__
// The inode whose size the system is made to report as `told_size`, or none. These two take
// the place of the C library's in this program.
static std::atomic<ino_t> sizeless{0};
static std::atomic<off_t> told_size{0};
static std::atomic<bool> next_size_fails{false};
// Done once, before and after the next size that is asked of an open file.
static std::function<void()> before_size, after_size;
static int report(int result, struct stat* found) noexcept {
    if (result == 0 && sizeless != 0 && found->st_ino == sizeless) found->st_size = told_size;
    return result;
}
extern "C" int fstat(int descriptor, struct stat* found) noexcept {
    if (next_size_fails.exchange(false)) {
        errno = EIO;
        return -1;
    }
    if (const auto before = std::exchange(before_size, {})) before();
    const int result = report(::fstatat(descriptor, "", found, AT_EMPTY_PATH), found);
    if (const auto after = std::exchange(after_size, {})) after();
    return result;
}
extern "C" int stat(const char* name, struct stat* found) noexcept {
    return report(::fstatat(AT_FDCWD, name, found, 0), found);
}
#endif

namespace {

int failures = 0;

#define CHECK(condition)                                                          \
    do {                                                                          \
        if (!(condition)) {                                                       \
            std::fprintf(stderr, "%s:%d: %s: failed: %s\n", __FILE__, __LINE__,   \
                         __func__, #condition);                                   \
            ++failures;                                                           \
        }                                                                         \
    } while (false)

// Something one thread waits for and another says.
class Signal {
public:
    void say() {
        const std::lock_guard lock(mutex_);
        said_ = true;
        changed_.notify_all();
    }
    void wait() {
        std::unique_lock lock(mutex_);
        changed_.wait(lock, [this] { return said_; });
    }

private:
    std::mutex mutex_;
    std::condition_variable changed_;
    bool said_ = false;
};

// Everything the reader gives, in order, as text: `ok a`, `end`, `err CODE`, and a
// status in brackets. `last` is said at the last thing a reader gives of itself.
// Read the rest once the reader is gone, or on its thread.
class Trace : public FileOutput {
public:
    explicit Trace(Signal& last) : last_(last) {}

    std::function<void(std::string_view)> on_line;
    void line(std::string&& text) override {
        given.push_back("ok " + text);
        if (on_line) on_line(text);
    }
    void end() override { given.push_back("end"); }
    void failed(const FileFailure& failure) override {
        given.push_back("err " + failure.code);
        message = failure.message;
        last_.say();
    }
    void status(FileStatus status) override {
        given.push_back(status == FileStatus::connecting  ? "[connecting]"
                        : status == FileStatus::connected ? "[connected]"
                                                          : "[not_connected]");
        if (status == FileStatus::not_connected) last_.say();
    }

    std::vector<std::string> given;
    std::string message;

private:
    Signal& last_;
};

using Given = std::vector<std::string>;

// A directory of the test's own, removed with its files.
struct Folder {
    fs::path path;

    Folder() {
        std::string name = (fs::temp_directory_path() / "hgl_std_file_reader_XXXXXX").string();
        if (::mkdtemp(name.data()) == nullptr) {
            std::perror("file_reader: mkdtemp");
            std::exit(1);
        }
        path = name;
    }
    ~Folder() { fs::remove_all(path); }

    std::string file(const char* name) const { return (path / name).string(); }
};

void write(const std::string& name, std::string_view bytes) {
    std::ofstream(name, std::ios::binary | std::ios::trunc) << bytes;
}

void append(const std::string& name, std::string_view bytes) {
    std::ofstream(name, std::ios::binary | std::ios::app) << bytes;
}

// How many times this process has the file open, the test's own writer included.
int times_open(const std::string& name) {
    struct stat wanted{};
    if (::stat(name.c_str(), &wanted) != 0) return 0;
    int count = 0;
    for (int descriptor = 0; descriptor < 256; ++descriptor) {
        struct stat open{};
        if (::fstat(descriptor, &open) == 0 && open.st_dev == wanted.st_dev &&
            open.st_ino == wanted.st_ino) {
            ++count;
        }
    }
    return count;
}

bool is_open(const std::string& name) { return times_open(name) != 0; }

int open_descriptor(const std::string& name) {
    struct stat wanted{};
    if (::stat(name.c_str(), &wanted) != 0) return -1;
    for (int descriptor = 0; descriptor < 256; ++descriptor) {
        struct stat open{};
        if (::fstat(descriptor, &open) == 0 && open.st_dev == wanted.st_dev &&
            open.st_ino == wanted.st_ino) {
            return descriptor;
        }
    }
    return -1;
}

std::string text_of(FileEvent event, std::uint64_t offset) {
    const char* names[] = {"absent", "opened", "end", "replaced", "rewound", "closed"};
    return names[static_cast<int>(event)] + (" " + std::to_string(offset));
}

// One event the reader must come to, and what the test does to the file there.
struct Step {
    std::string event;
    std::function<void()> then = [] {};
};

// Follows `options.file_name` through the steps, which must be exactly the reader's
// events. At the last step the reader is stopped, unless that step is `closed`: then the
// reader has failed, and ends itself. An event that is not the next step's stops the
// reader too, so a wrong one fails a check and does not hang.
Given follow(FileReaderOptions options, const std::vector<Step>& steps,
             std::function<void(std::string_view)> on_line = {}) {
    Signal over;
    Trace trace(over);
    trace.on_line = std::move(on_line);
    FileReader* running = nullptr;
    std::size_t at = 0;
    bool stopped = false;
    std::vector<std::string> unexpected;
    options.follow = true;
    options.look_every = std::chrono::milliseconds(0);
    options.on_event = [&](FileEvent event, std::uint64_t offset) {
        const std::string what = text_of(event, offset);
        if (stopped) {
            // The file is released, and that is all.
            if (event != FileEvent::closed) unexpected.push_back(what + " after the stop");
            return;
        }
        const std::string wanted = at < steps.size() ? steps[at].event : "nothing";
        if (what == wanted) {
            steps[at].then();
            if (++at < steps.size() || event == FileEvent::closed) return;
        } else {
            unexpected.push_back(what + " in place of " + wanted);
        }
        stopped = true;
        running->stop();
        over.say();
    };
    {
        FileReader reader(options, trace);
        running = &reader;
        reader.start();
        over.wait();
    }
    for (const auto& what : unexpected) {
        std::fprintf(stderr, "%s:%d: follow: failed: %s\n", __FILE__, __LINE__, what.c_str());
        ++failures;
    }
    CHECK(at == steps.size());
    CHECK(!is_open(options.file_name));
    return trace.given;
}

// Reads the file once, to its end or to a failure.
struct Read {
    Given given;
    std::string message;
};

Read read_once(FileReaderOptions options) {
    Signal over;
    Trace trace(over);
    {
        FileReader reader(std::move(options), trace);
        reader.start();
        over.wait();
    }
    return {trace.given, trace.message};
}

FileReaderOptions named(const std::string& name, std::size_t max_line_length = 64) {
    FileReaderOptions options;
    options.file_name = name;
    options.max_line_length = max_line_length;
    return options;
}

Read read_bytes(std::string_view bytes, std::size_t max_line_length = 64) {
    const Folder folder;
    write(folder.file("events"), bytes);
    return read_once(named(folder.file("events"), max_line_length));
}

void follow_a_static_file_with_zero_reported_size() {
#ifdef __linux__
    for (const char* name : {"/proc/version", "/sys/fs/cgroup/cgroup.controllers"}) {
        struct stat info{};
        if (::stat(name, &info) != 0 || info.st_size != 0) continue;
        std::string line;
        CHECK(std::getline(std::ifstream(name), line));
        const auto end = "end " + std::to_string(line.size() + 1);
        CHECK((follow(named(name, 4096), {{"opened 0"}, {end}, {end}}) ==
               Given{"[connected]", "ok " + line}));
    }
#endif
}

// As a FUSE file with direct I/O may be: a regular file of size zero that has bytes. No
// list of filesystems names them all, so the answers of the system are changed here.
void follow_a_static_file_of_any_filesystem() {
#ifdef __linux__
    const Folder folder;
    const auto name = folder.file("events");
    write(name, "ok\n");
    struct stat info{};
    CHECK(::stat(name.c_str(), &info) == 0);
    sizeless = info.st_ino;
    const Given given = follow(named(name), {{"opened 0"}, {"end 3"}, {"end 3", [&] {
        fs::rename(name, folder.file("old"));
        write(name, "new\n");
    }}, {"replaced 3"}, {"end 3"}, {"closed 3"}, {"opened 0"}, {"end 4"}});
    sizeless = 0;
    CHECK((given == Given{"[connected]", "ok ok", "ok new"}));
#endif
}

// The same where the size that is told holds the first of two reads, and not both.
void follow_a_static_file_that_tells_too_little() {
#ifdef __linux__
    const Folder folder;
    const auto name = folder.file("events");
    write(name, "ab\ncd\n");
    struct stat info{};
    CHECK(::stat(name.c_str(), &info) == 0);
    auto options = named(name);
    options.read_size = 3;
    told_size = 3;
    sizeless = info.st_ino;
    const Given given = follow(options, {{"opened 0"}, {"end 6"}, {"end 6"}});
    sizeless = 0;
    told_size = 0;
    CHECK((given == Given{"[connected]", "ok ab", "ok cd"}));
#endif
}

// Cut as soon as it was read, and written again before the next look (STDFILE-6).
void follow_a_cut_right_after_a_read() {
#ifdef __linux__
    const Folder folder;
    const auto name = folder.file("events");
    write(name, "a\nfrag");
    const Given given = follow(named(name), {{"opened 0", [&] {
                                                 before_size = [&] { fs::resize_file(name, 0); };
                                             }},
                                             {"rewound 0"}, {"end 6"}},
                               [&](std::string_view line) {
                                   if (line == "a") append(name, "fresh\n");
                               });
    CHECK((given == Given{"[connected]", "ok a", "ok fresh"}));
#endif
}

// Cut, with bytes back where the last one was, and cut whole between the two looks of one
// check (STDFILE-6). Cut in part at first, the size falls at the second look. Cut whole both
// times, it is zero as at the opening: the time and the text show that it was written anew.
void follow_a_cut_between_two_sizes() {
#ifdef __linux__
    struct Case {
        std::uintmax_t cut_to;
        const char* added;
    };
    for (const Case& one : {Case{3, "rag"}, Case{0, "other\n"}}) {
        const Folder folder;
        const auto name = folder.file("events");
        write(name, "");
        // Long ago, so that a write shows in the time however coarse the clock is.
        fs::last_write_time(name, fs::last_write_time(name) - std::chrono::hours(1));
        auto options = named(name);
        options.on_short = [&](int) {
            append(name, one.added);
            before_size = [&] { fs::resize_file(name, 0); };
            after_size = [&] { append(name, "fresh\n"); };
        };
        const Given given = follow(options, {{"opened 0", [&] {
                                                  append(name, "a\nfrag");
                                                  before_size = [&] { fs::resize_file(name, one.cut_to); };
                                              }},
                                             {"rewound 0"}, {"end 6"}});
        CHECK((given == Given{"[connected]", "ok a", "ok fresh"}));
    }
#endif
}

// What was read comes before the failure to ask for the size, a line that fails too (STDFILE-8).
void a_size_that_fails_after_a_read() {
#ifdef __linux__
    const std::pair<const char*, const char*> cases[] = {{"ok\n", "err std.file.read"},
                                                         {"ok\n\xff\n", "err std.file.encoding"}};
    for (const auto& [bytes, error] : cases) {
        const Folder folder;
        const auto name = folder.file("events");
        write(name, bytes);
        const Given given = follow(named(name), {{"opened 0", [] { next_size_fails = true; }},
                                                 {"closed " + std::to_string(std::strlen(bytes))}});
        CHECK((given == Given{"[connected]", "ok ok", error}));

        auto options = named(name);
        options.on_event = [](FileEvent event, std::uint64_t) {
            if (event == FileEvent::opened) next_size_fails = true;
        };
        CHECK((read_once(options).given == given));
    }
#endif
}

void follow_a_cut_before_a_fast_append() {
    const Folder folder;
    const auto name = folder.file("events");
    write(name, "a\nfrag");
    auto options = named(name);
    options.on_short = [&](int) { append(name, "fresh\n"); };
    const Given given = follow(options, {{"opened 0"},
                                         {"end 6", [&] { fs::resize_file(name, 0); }},
                                         {"rewound 0"}, {"end 6"}});
    CHECK((given == Given{"[connected]", "ok a", "ok fresh"}));
}

// Cut, filled again past what was read, cut once more, and filled again: each size that is
// asked for is too small, and the bytes between are there. Both cuts count (STDFILE-6).
void follow_two_cuts_and_two_appends() {
#ifdef __linux__
    const Folder folder;
    const auto name = folder.file("events");
    write(name, "a\nfrag");
    auto options = named(name);
    options.on_short = [&, first = true](int) mutable {
        if (!std::exchange(first, false)) return;
        append(name, "other\n");
        before_size = [&] { fs::resize_file(name, 0); };
        after_size = [&] { append(name, "fresh\n"); };
    };
    const Given given = follow(options, {{"opened 0"},
                                         {"end 6", [&] { fs::resize_file(name, 0); }},
                                         {"rewound 0"}, {"rewound 0"}, {"end 6"}});
    CHECK((given == Given{"[connected]", "ok a", "ok other", "ok fresh"}));
#endif
}

// A file that tells no size and grows is not read again from byte zero, though its time
// changes: what was read is still there. The second text is longer than what is compared.
void follow_a_file_that_tells_no_size_and_grows() {
#ifdef __linux__
    const Folder folder;
    const auto name = folder.file("events");
    write(name, "ok\n");
    fs::last_write_time(name, fs::last_write_time(name) - std::chrono::hours(1));
    struct stat info{};
    CHECK(::stat(name.c_str(), &info) == 0);
    sizeless = info.st_ino;
    const std::string text(600, 'x');
    const Given given = follow(named(name, 1000), {{"opened 0"},
                                                   {"end 3", [&] { append(name, text + "\n"); }},
                                                   {"end 604", [&] { append(name, "c\n"); }},
                                                   {"end 606"}});
    sizeless = 0;
    CHECK((given == Given{"[connected]", "ok ok", "ok " + text, "ok c"}));
#endif
}

// A file whose text is made for each read is not read again from byte zero while its
// modification time stays, whatever else changes: its size, or its permissions.
void follow_a_file_with_new_text_at_each_read() {
#ifdef __linux__
    for (const off_t told : {0, 1}) {
        const Folder folder;
        const auto name = folder.file("events");
        write(name, "a\nb\n");
        struct stat info{};
        CHECK(::stat(name.c_str(), &info) == 0);
        sizeless = info.st_ino;
        const Given given = follow(named(name), {{"opened 0"}, {"end 4", [&] {
            const auto time = fs::last_write_time(name);
            std::fstream(name, std::ios::binary | std::ios::in | std::ios::out) << "c\nde";
            fs::last_write_time(name, time);
            CHECK(::chmod(name.c_str(), 0600) == 0);
            told_size = told;
        }}, {"end 4"}, {"end 4"}});
        sizeless = 0;
        told_size = 0;
        CHECK((given == Given{"[connected]", "ok a", "ok b"}));
    }
#endif
}

void follow_a_cut_during_the_first_read() {
    const Folder folder;
    const auto name = folder.file("events");
    write(name, "");
    auto options = named(name);
    options.on_short = [&](int) { append(name, "fresh\n"); };
    const Given given = follow(options, {{"opened 0", [&] { append(name, "a\nfrag"); }},
                                         {"rewound 0"}, {"end 6"}},
                               [&](std::string_view line) {
                                   if (line == "a") fs::resize_file(name, 0);
                               });
    CHECK((given == Given{"[connected]", "ok a", "ok fresh"}));
}

void follow_probe_failure() {
#ifdef __linux__
    const std::string source = "/proc/version";
    struct stat info{};
    if (::stat(source.c_str(), &info) != 0 || info.st_size != 0) return;
    std::string version;
    std::getline(std::ifstream(source), version);
    const auto length = std::to_string(version.size() + 1);
    // Probe after the read, at EOF, then during replacement before and after opening the new file.
    for (int fail_at : {1, 2, 3, 4}) {
        const Folder folder;
        const auto name = folder.file("events");
        fs::create_symlink(source, name);
        auto options = named(name, 4096);
        int probes = 0;
        options.on_short = [&](int fd) {
            if (++probes != fail_at) return;
            if (fail_at == 4) CHECK(is_open(name));
            // Make the next pread fail without freeing the reader's descriptor.
            const int sink = ::open("/dev/null", O_WRONLY);
            CHECK(sink >= 0);
            if (sink >= 0) {
                CHECK(::dup2(sink, fd) == fd);
                CHECK(::close(sink) == 0);
            }
        };
        std::vector<Step> steps{{"opened 0"}};
        if (fail_at > 2) {
            steps.push_back({"end " + length, [&] {
                fs::remove(name);
                write(name, "new\n");
            }});
        }
        steps.push_back({"closed " + length, [&] { CHECK(!is_open(name)); }});
        CHECK((follow(options, steps) == Given{"[connected]", "ok " + version, "err std.file.read"}));
        CHECK(probes == fail_at);
    }
#endif
}

void check_1_read_once() {
    CHECK((read_bytes("a\na\n\nb").given ==
           Given{"[connected]", "ok a", "ok a", "ok ", "ok b", "end", "[not_connected]"}));
    CHECK((read_bytes("").given == Given{"[connected]", "end", "[not_connected]"}));
    CHECK((read_bytes("a\r\n\xEF\xBB\xBF" "b\r").given ==
           Given{"[connected]", "ok a", "ok \xEF\xBB\xBF" "b\r", "end", "[not_connected]"}));

    // More than one read, divided anywhere.
    for (const std::size_t size : {1, 2, 3, 5}) {
        const Folder folder;
        write(folder.file("events"), "a\r\n\xE2\x82\xAC\nlast");
        FileReaderOptions options = named(folder.file("events"));
        options.read_size = size;
        CHECK((read_once(options).given == Given{"[connected]", "ok a", "ok \xE2\x82\xAC",
                                                 "ok last", "end", "[not_connected]"}));
    }
}

// For `read_lines` (STDFILE-14, STDFILE-15): all on the caller's thread, and `follow` is
// not used.
void read_on_the_callers_thread() {
    const Folder folder;
    const auto name = folder.file("events");
    const auto read = [](FileReaderOptions options) {
        Signal over;
        Trace trace(over);
        const auto caller = std::this_thread::get_id();
        trace.on_line = [caller](std::string_view) { CHECK(std::this_thread::get_id() == caller); };
        options.follow = true;
        FileReader::read_here(std::move(options), trace);
        return Read{trace.given, trace.message};
    };
    write(name, "a\r\n\nb");
    CHECK((read(named(name)).given == Given{"[connected]", "ok a", "ok ", "ok b", "end", "[not_connected]"}));
    CHECK(!is_open(name));
    write(name, "a\n\xFF\nb\n");
    const Read bad = read(named(name));
    CHECK((bad.given == Given{"[connected]", "ok a", "err std.file.encoding"}));
    CHECK(bad.message == "line 2 of " + name + " is not UTF-8: \\xFF");
    CHECK((read(named(folder.file("none"))).given == Given{"err std.file.open"}));
}

// Each line that is read has another one written, so the file always has more. The
// writer gives up after many, so that a reader without the bound fails and does not hang.
void a_file_that_grows_is_read_to_the_size_it_had() {
    for (const bool here : {true, false}) {
        for (const std::size_t size : {1, 3, 64}) {
            const Folder folder;
            const auto name = folder.file("events");
            write(name, "a\nb\nlast");
            auto options = named(name);
            options.read_size = size;
            Signal over;
            Trace trace(over);
            int written = 0;
            trace.on_line = [&](std::string_view) {
                if (++written <= 100) append(name, "more\nmore\n");
            };
            if (here) {
                FileReader::read_here(options, trace);
            } else {
                FileReader reader(options, trace);
                reader.start();
                over.wait();
            }
            CHECK((trace.given ==
                   Given{"[connected]", "ok a", "ok b", "ok last", "end", "[not_connected]"}));
        }
    }

    // Empty when it was opened, and written to before the first read.
    const Folder folder;
    const auto name = folder.file("events");
    write(name, "");
    auto options = named(name);
    options.on_event = [&](FileEvent event, std::uint64_t) {
        if (event == FileEvent::opened) append(name, "late\n");
    };
    CHECK((read_once(options).given == Given{"[connected]", "end", "[not_connected]"}));
}

// The size alone cannot tell such a writer: each time the reader has read past the size
// the file had, the file is cut back to it before the reader asks for the size, and grows
// again after. The writer gives up after many, so that a wrong reader does not hang.
void a_file_that_grows_and_is_cut_back_ends() {
#ifdef __linux__
    for (const std::string text : {"", "a\nb\n"}) {
        const Folder folder;
        const auto name = folder.file("events");
        write(name, text);
        // Long ago, so that a write shows in the time however coarse the clock is.
        fs::last_write_time(name, fs::last_write_time(name) - std::chrono::hours(1));
        int cuts = 0;
        std::function<void()> cut = [&] {
            fs::resize_file(name, text.size());
            after_size = [&] {
                if (++cuts > 100) return;
                append(name, std::string(text.size() + 64 * cuts, 'x') + "\nlate\n");
                before_size = cut;
            };
        };
        auto options = named(name, 1 << 20);
        options.on_event = [&](FileEvent event, std::uint64_t) {
            if (event != FileEvent::opened) return;
            append(name, "late\n");
            before_size = cut;
        };
        Signal over;
        Trace trace(over);
        FileReader::read_here(options, trace);
        before_size = {};
        after_size = {};
        Given wanted{"[connected]"};
        if (!text.empty()) wanted.insert(wanted.end(), {"ok a", "ok b"});
        wanted.insert(wanted.end(), {"end", "[not_connected]"});
        CHECK(trace.given == wanted);
        // One look for each read: that of the text, if there is any, and the one past it.
        CHECK(cuts == (text.empty() ? 1 : 2));
    }
#endif
}

// Cut while it is read, and still smaller than it was: what is there now may have been added,
// and a line that the cut divides is no line (STDFILE-3).
void read_once_a_file_that_is_cut() {
    struct Case {
        const char* text;
        std::size_t read_size;
        std::uintmax_t cut_to;
        const char* added;
    };
    for (const Case& one : {Case{"a\nold\n", 2, 2, "x\n"}, Case{"a\nolder\n", 4, 4, ""}}) {
        const Folder folder;
        const auto name = folder.file("events");
        write(name, one.text);
        auto options = named(name);
        options.read_size = one.read_size;
        Signal over;
        Trace trace(over);
        trace.on_line = [&](std::string_view line) {
            if (line != "a") return;
            fs::resize_file(name, one.cut_to);
            append(name, one.added);
        };
        FileReader::read_here(options, trace);
        CHECK((trace.given == Given{"[connected]", "ok a", "end", "[not_connected]"}));
    }
}

// A change of the file's metadata ends the read of one whose size is no count of its bytes,
// wherever that is: the lines so far are given, and no failure (STDFILE-3, STDFILE-14).
void read_once_ends_early_inside_a_line() {
#ifdef __linux__
    struct Case {
        const char* text;
        off_t told;
        int looks;  // the look at the size that the change comes before
        Given lines;
    };
    const Case cases[] = {
        {"\xC3\xA9\n", 1, 2, {}},  // inside a character
        {"a\n\xC3\xA9\n", 3, 2, {"ok a"}},
        {"a\nbc\n", 3, 2, {"ok a", "ok b"}},  // all that the file said that it had
        {"ab\ncdef\n", 1, 3, {"ok ab"}},      // past that, inside a line
        {"a\n\xFF\xC3\xA9\n", 4, 2, {"ok a", "err std.file.encoding"}},
    };
    for (const auto& one : cases) {
        const Folder folder;
        const auto name = folder.file("events");
        write(name, one.text);
        struct stat info{};
        CHECK(::stat(name.c_str(), &info) == 0);
        auto options = named(name);
        options.read_size = 4;
        int left = one.looks;
        std::function<void()> look = [&] {
            if (--left > 0) {
                before_size = look;
                return;
            }
            // The time, as a change of the permissions can fall in the clock tick of the write.
            fs::last_write_time(name, fs::last_write_time(name) - std::chrono::hours(1));
        };
        options.on_event = [&](FileEvent event, std::uint64_t) {
            if (event == FileEvent::opened) before_size = look;
        };
        told_size = one.told;
        sizeless = info.st_ino;
        const Read read = read_once(options);
        sizeless = 0;
        told_size = 0;
        before_size = {};
        Given wanted{"[connected]"};
        wanted.insert(wanted.end(), one.lines.begin(), one.lines.end());
        if (!wanted.back().starts_with("err")) {
            wanted.insert(wanted.end(), {"end", "[not_connected]"});
        }
        CHECK(read.given == wanted);
        CHECK(left == 0);
    }
#endif
}

// A size that is no count of the bytes does not cut the text off, on any filesystem: the
// answers of the system are changed here. It may be zero, or hold a part of the text.
void read_once_a_file_that_tells_too_little() {
#ifdef __linux__
    for (const int told : {0, 3, 4}) {
        const Folder folder;
        const auto name = folder.file("events");
        write(name, "ab\ncd\nlast");
        struct stat info{};
        CHECK(::stat(name.c_str(), &info) == 0);
        told_size = told;
        sizeless = info.st_ino;
        const Read read = read_once(named(name));
        sizeless = 0;
        told_size = 0;
        CHECK((read.given ==
               Given{"[connected]", "ok ab", "ok cd", "ok last", "end", "[not_connected]"}));
    }
#endif
}

// A file of /proc reports a size of zero, and is read all the same.
void read_once_a_file_with_zero_reported_size() {
#ifdef __linux__
    const std::string name = "/proc/version";
    struct stat info{};
    if (::stat(name.c_str(), &info) != 0 || info.st_size != 0) return;
    std::string line;
    CHECK(std::getline(std::ifstream(name), line));
    CHECK((read_once(named(name, 4096)).given ==
           Given{"[connected]", "ok " + line, "end", "[not_connected]"}));
#endif
}

void failure_to_open() {
    const Folder folder;
    const Read missing = read_once(named(folder.file("none")));
    CHECK((missing.given == Given{"err std.file.open"}));
    CHECK(missing.message.starts_with("cannot open " + folder.file("none") + ": "));

    CHECK((read_once(named(folder.path.string())).given == Given{"err std.file.open"}));

    // A pipe with no writer must not hold the reader.
    CHECK(::mkfifo(folder.file("pipe").c_str(), 0600) == 0);
    CHECK((read_once(named(folder.file("pipe"))).given == Given{"err std.file.open"}));

    // The bytes after a NUL are part of the name, so this is not the file `events`.
    write(folder.file("events"), "a\n");
    CHECK((read_once(named(folder.file("events") + "\0x"s)).given == Given{"err std.file.open"}));

    // The superuser may read any file, so there is nothing to see as one.
    if (::geteuid() != 0) {
        CHECK(::chmod(folder.file("events").c_str(), 0) == 0);
        CHECK((read_once(named(folder.file("events"))).given == Given{"err std.file.open"}));
    }

    // Following waits for a missing file alone: any other failure ends it.
    CHECK((read_once(named("")).given == Given{"err std.file.open"}));
    CHECK((follow(named(""), {}) == Given{"err std.file.open"}));
    CHECK((follow(named(folder.path.string()), {}) == Given{"err std.file.open"}));
    CHECK((follow(named(folder.file("events") + "/x"), {}) == Given{"err std.file.open"}));
}

void failure_to_read() {
#ifdef __linux__
    // A regular file to `fstat`, whose first page is not there to read.
    CHECK((read_once(named("/proc/self/mem")).given == Given{"[connected]", "err std.file.read"}));
#endif
}

// Checks 2 to 6 of the issue, in one run of one reader.
void checks_2_to_6_follow() {
    const Folder folder;
    const std::string name = folder.file("events");
    const std::string old = folder.file("events.1");
    write(name, "a\n");
    std::ofstream old_writer(name, std::ios::binary | std::ios::app);
    const auto write_old = [&](std::string_view bytes) { old_writer << bytes << std::flush; };

    const Given given = follow(
        named(name),
        {
            {"opened 0"},
            {"end 2", [&] { write_old("b"); }},
            {"end 3", [&] { write_old("c\n"); }},
            // Rename and replace, with a writer still at the old file.
            {"end 5",
             [&] {
                 fs::rename(name, old);
                 write(name, "new-from-start\n");
                 write_old("old\n");
             }},
            {"replaced 5",
             [&] {
                 write_old("late\nx");
                 // Equal sizes, so that no shorter file is what makes the switch.
                 CHECK(fs::file_size(old) == 15);
                 CHECK(fs::file_size(name) == 15);
             }},
            {"end 15", [&] { CHECK(times_open(old) == 2); }},
            {"closed 15", [&] { CHECK(times_open(old) == 1); }},
            {"opened 0"},
            // After the switch, the old file is nothing to the reader.
            {"end 15",
             [&] {
                 write_old("ignored\n");
                 append(name, "next\n");
             }},
            {"end 20", [&] { append(name, "partial"); }},
            {"end 27", [&] { fs::resize_file(name, 0); }},
            {"rewound 0", [&] { append(name, "fresh\n"); }},
            {"end 6", [&] { append(name, "fragment"); }},
            {"end 14", [&] { CHECK(is_open(name)); }},
        });
    CHECK((given == Given{"[connected]", "ok a", "ok bc", "ok old", "ok late",
                          "ok new-from-start", "ok next", "ok fresh"}));
}

void check_7_follow_a_name_no_file_has() {
    const Folder folder;
    const std::string name = folder.file("events");
    const Given given = follow(named(name), {
                                                {"absent 0"},
                                                {"absent 0"},
                                                {"absent 0", [&] { write(name, "a\n"); }},
                                                {"opened 0"},
                                                {"end 2"},
                                                {"end 2"},
                                            });
    CHECK((given == Given{"[connecting]", "[connected]", "ok a"}));
}

void check_8_a_line_that_is_not_utf8() {
    const Read read = read_bytes("a\n\xFF\nb\n");
    CHECK((read.given == Given{"[connected]", "ok a", "err std.file.encoding"}));
    CHECK(read.message.starts_with("line 2 of "));

    // One bad line ends a file that is followed, too.
    const Folder folder;
    const std::string name = folder.file("events");
    write(name, "a\n");
    CHECK((follow(named(name), {{"opened 0"},
                                {"end 2", [&] { append(name, "b\n\xFF\nc\n"); }},
                                {"closed 8"}}) ==
           Given{"[connected]", "ok a", "ok b", "err std.file.encoding"}));
}

void check_9_a_line_has_a_limit() {
    CHECK((read_bytes("abcd\nabcd\r\nabcd", 4).given == Given{"[connected]", "ok abcd", "ok abcd",
                                                              "ok abcd", "end",
                                                              "[not_connected]"}));
    const Read read = read_bytes("abcd\nabcde\nb\n", 4);
    CHECK((read.given == Given{"[connected]", "ok abcd", "err std.file.line_length"}));
    CHECK(read.message.starts_with("line 2 of "));
    CHECK(read.message.find(" is longer than 4 bytes and starts with: ") != std::string::npos);
    // The last line, which only the end of the file ends.
    CHECK((read_bytes("abcd\r", 4).given == Given{"[connected]", "err std.file.line_length"}));

    // Following does not wait for the line's end.
    const Folder folder;
    const std::string name = folder.file("events");
    write(name, "abcd");
    CHECK((follow(named(name, 4),
                  {{"opened 0"}, {"end 4", [&] { append(name, "e"); }}, {"closed 5"}}) ==
           Given{"[connected]", "err std.file.line_length"}));
}

void check_10_a_line_end_and_a_character_in_two_appends() {
    const Folder folder;
    const std::string name = folder.file("events");
    write(name, "a\r");
    CHECK((follow(named(name), {
                                   {"opened 0"},
                                   {"end 2", [&] { append(name, "\n\xE2\x82"); }},
                                   {"end 5", [&] { append(name, "\xAC\n"); }},
                                   {"end 7"},
                               }) == Given{"[connected]", "ok a", "ok \xE2\x82\xAC"}));
}

// STDFILE-5: while no file has the name, the one that had it is still followed.
void follow_while_the_name_is_absent() {
    const Folder folder;
    const std::string name = folder.file("events");
    const std::string old = folder.file("events.1");
    write(name, "a\n");
    CHECK((follow(named(name),
                  {
                      {"opened 0"},
                      {"end 2", [&] { fs::rename(name, old); }},
                      {"end 2", [&] { append(old, "b\n"); }},
                      {"end 4", [&] { fs::rename(old, name); }},  // the same file again
                      {"end 4", [&] { fs::remove(name); }},
                      {"end 4", [&] { write(name, "c\n"); }},
                      {"replaced 4"},
                      {"end 4"},
                      {"closed 4"},
                      {"opened 0"},
                      {"end 2"},
                  }) == Given{"[connected]", "ok a", "ok b", "ok c"}));
}

// STDFILE-5 and STDFILE-6: a file is cut and loses its name, and a late write then makes it
// as long as what was read of it before. The write is given, and the old fragment is not.
void follow_a_file_that_is_cut_and_replaced() {
    const Folder folder;
    const std::string name = folder.file("events");
    const std::string old = folder.file("events.1");
    write(name, "a\nfrag");
    CHECK((follow(named(name), {
                                   {"opened 0"},
                                   {"end 6",
                                    [&] {
                                        fs::resize_file(name, 0);
                                        fs::rename(name, old);
                                        write(name, "new\n");
                                    }},
                                   {"rewound 0"},
                                   {"replaced 0", [&] { append(old, "late1\n"); }},
                                   {"end 6"},
                                   {"closed 6"},
                                   {"opened 0"},
                                   {"end 4"},
                               }) == Given{"[connected]", "ok a", "ok late1", "ok new"}));
}

// A second replacement during the last read of the old file: no file is passed over.
void follow_through_two_replacements() {
    const Folder folder;
    const std::string name = folder.file("events");
    write(name, "a\n");
    const auto replace = [&](const char* old, std::string_view bytes) {
        fs::rename(name, folder.file(old));
        write(name, bytes);
    };
    CHECK((follow(named(name), {
                                   {"opened 0"},
                                   {"end 2", [&] { replace("1", "b\n"); }},
                                   {"replaced 2", [&] { replace("2", "c\n"); }},
                                   {"end 2"},
                                   {"closed 2"},
                                   {"opened 0"},
                                   {"end 2"},
                                   {"replaced 2"},
                                   {"end 2"},
                                   {"closed 2"},
                                   {"opened 0"},
                                   {"end 2"},
                               }) == Given{"[connected]", "ok a", "ok b", "ok c"}));
}

// A file that takes the name and cannot be read: the old one's lines, then the failure.
void follow_to_a_replacement_that_fails() {
    const Folder folder;
    const std::string name = folder.file("events");
    const std::string old = folder.file("events.1");
    write(name, "a\n");
    CHECK((follow(named(name), {
                                   {"opened 0"},
                                   {"end 2",
                                    [&] {
                                        fs::rename(name, old);
                                        fs::create_directory(name);
                                    }},
                                   {"replaced 2", [&] { append(old, "late\n"); }},
                                   {"end 7"},
                                   {"closed 7"},
                               }) == Given{"[connected]", "ok a", "ok late", "err std.file.open"}));
}

// Draining a rotated file that fails must release both the old file and its replacement
// before `failed` is given (hgl_std#122).
void follow_draining_failure_releases_replacement() {
    const auto check_case = [](std::string_view append_old, std::size_t max_line_length,
                               std::uint64_t closed_offset, const Given& expected_given) {
        const Folder folder;
        const std::string name = folder.file("events");
        const std::string old = folder.file("events.1");
        write(name, "a\n");

        Signal over;
        class CheckClosed : public Trace {
        public:
            CheckClosed(Signal& last, const std::string& old_file, const std::string& next_file)
                : Trace(last), old_(old_file), next_(next_file) {}

            void failed(const FileFailure& failure) override {
                old_open = is_open(old_);
                next_open = is_open(next_);
                Trace::failed(failure);
            }

            bool old_open = true;
            bool next_open = true;

        private:
            const std::string& old_;
            const std::string& next_;
        } trace(over, old, name);

        FileReaderOptions options = named(name, max_line_length);
        options.follow = true;
        options.look_every = std::chrono::milliseconds(0);
        const std::string expected_closed = "closed " + std::to_string(closed_offset);
        bool replaced_saw_both_open = false;
        bool closed_saw_both_closed = false;
        bool stopped = false;
        int step = 0;
        FileReader* running = nullptr;
        options.on_event = [&](FileEvent event, std::uint64_t offset) {
            if (stopped) return;
            const std::string what = text_of(event, offset);
            if (step == 0 && what == "opened 0") {
                ++step;
                return;
            }
            if (step == 1 && what == "end 2") {
                fs::rename(name, old);
                write(name, "new\n");
                append(old, append_old);
                ++step;
                return;
            }
            if (step == 2 && what == "replaced 2") {
                replaced_saw_both_open = is_open(old) && is_open(name);
                ++step;
                return;
            }
            if (step == 3 && what == expected_closed) {
                closed_saw_both_closed = !is_open(old) && !is_open(name);
                ++step;
                return;
            }
            stopped = true;
            running->stop();
            over.say();
        };
        {
            FileReader reader(options, trace);
            running = &reader;
            reader.start();
            over.wait();
        }
        CHECK(step == 4);
        CHECK(replaced_saw_both_open);
        CHECK(closed_saw_both_closed);
        CHECK(!trace.old_open);
        CHECK(!trace.next_open);
        CHECK(trace.given == expected_given);
        CHECK(!is_open(old));
        CHECK(!is_open(name));
    };

    check_case("late\n\xFF\n", 64, 9,
               Given{"[connected]", "ok a", "ok late", "err std.file.encoding"});
    check_case("bcde\n", 3, 7, Given{"[connected]", "ok a", "err std.file.line_length"});
}

// Failing to fstat the open file during replacement() must report std.file.read rather
// than skipping identity checks (hgl_std#122).
void follow_replacement_fstat_failure() {
    // First fstat in replacement() fails.
    {
        const Folder folder;
        const std::string name = folder.file("events");
        const std::string old = folder.file("events.1");
        write(name, "a\n");
        CHECK((follow(named(name),
                      {
                          {"opened 0"},
                          {"end 2",
                           [&] {
                               const int descriptor = open_descriptor(name);
                               CHECK(descriptor >= 0);
                               fs::rename(name, old);
                               fs::create_directory(name);
                               if (descriptor >= 0) CHECK(::close(descriptor) == 0);
                           }},
                          {"closed 2"},
                      }) == Given{"[connected]", "ok a", "err std.file.read"}));
    }

    // Second fstat in replacement() fails after open_name() opens a valid regular
    // replacement. Keeping a lower placeholder fd open until rewound ensures open_name()
    // takes the placeholder's slot instead of reusing the closed old descriptor, so the
    // second fstat fails with EBADF while next.file is live.
    {
        const Folder folder;
        const std::string name = folder.file("events");
        const std::string old = folder.file("events.1");
        write(name, "a\n");

        int placeholder = ::open("/dev/null", O_RDONLY | O_CLOEXEC);
        CHECK(placeholder >= 0);

        Signal over;
        class CheckClosed : public Trace {
        public:
            CheckClosed(Signal& last, const std::string& old_file, const std::string& next_file)
                : Trace(last), old_(old_file), next_(next_file) {}

            void failed(const FileFailure& failure) override {
                old_open = is_open(old_);
                next_open = is_open(next_);
                Trace::failed(failure);
            }

            bool old_open = true;
            bool next_open = true;

        private:
            const std::string& old_;
            const std::string& next_;
        } trace(over, old, name);

        FileReaderOptions options = named(name);
        options.follow = true;
        options.look_every = std::chrono::milliseconds(0);
        bool closed_saw_both_closed = false;
        bool descriptors_ordered = false;
        bool stopped = false;
        int step = 0;
        FileReader* running = nullptr;
        options.on_event = [&](FileEvent event, std::uint64_t offset) {
            if (stopped) return;
            const std::string what = text_of(event, offset);
            if (step == 0 && what == "opened 0") {
                ++step;
                return;
            }
            if (step == 1 && what == "end 2") {
                fs::resize_file(name, 0);
                fs::rename(name, old);
                write(name, "new\n");
                ++step;
                return;
            }
            if (step == 2 && what == "rewound 0") {
                const int descriptor = open_descriptor(old);
                descriptors_ordered = placeholder >= 0 && descriptor > placeholder;
                if (placeholder >= 0) ::close(std::exchange(placeholder, -1));
                if (descriptor >= 0) ::close(descriptor);
                ++step;
                return;
            }
            if (step == 3 && what == "closed 0") {
                closed_saw_both_closed = !is_open(old) && !is_open(name);
                ++step;
                return;
            }
            stopped = true;
            running->stop();
            over.say();
        };
        {
            FileReader reader(options, trace);
            running = &reader;
            reader.start();
            over.wait();
        }
        if (placeholder >= 0) ::close(placeholder);
        CHECK(step == 4);
        CHECK(descriptors_ordered);
        CHECK(closed_saw_both_closed);
        CHECK(!trace.old_open);
        CHECK(!trace.next_open);
        CHECK((trace.given == Given{"[connected]", "ok a", "err std.file.read"}));
        CHECK(!is_open(old));
        CHECK(!is_open(name));
    }
}

// An output with room for one line, which the test takes out one at a time. A line that
// finds no room waits, as the connector's `send_blocking` does, until it is taken or the
// output is closed.
class OneLine : public FileOutput {
public:
    void line(std::string&& text) override {
        std::unique_lock lock(mutex_);
        ++offered;
        if (held_) {
            waiting_ = true;
            changed_.notify_all();
        }
        changed_.wait(lock, [this] { return closed_ || !held_; });
        waiting_ = false;
        if (closed_) return;
        held_ = true;
        text_ = std::move(text);
        changed_.notify_all();
    }
    void end() override { line("(end)"); }
    void failed(const FileFailure& failure) override { line("(" + failure.code + ")"); }
    void status(FileStatus) override {}

    std::string take() {
        std::unique_lock lock(mutex_);
        changed_.wait(lock, [this] { return held_; });
        held_ = false;
        changed_.notify_all();
        return text_;
    }
    void wait_until_a_line_waits() {
        std::unique_lock lock(mutex_);
        changed_.wait(lock, [this] { return waiting_; });
    }
    void close() {
        const std::lock_guard lock(mutex_);
        closed_ = true;
        changed_.notify_all();
    }

    int offered = 0;  // the calls of `line`; read once the reader is gone

private:
    std::mutex mutex_;
    std::condition_variable changed_;
    std::string text_;
    bool held_ = false;
    bool waiting_ = false;
    bool closed_ = false;
};

// STDFILE-10.
void a_full_queue_drops_no_line() {
    const Folder folder;
    std::string bytes;
    for (int at = 0; at < 1'000; ++at) bytes += std::to_string(at) + "\n";
    write(folder.file("events"), bytes);

    OneLine output;
    FileReader reader(named(folder.file("events")), output);
    reader.start();
    output.wait_until_a_line_waits();
    for (int at = 0; at < 1'000; ++at) CHECK(output.take() == std::to_string(at));
    CHECK(output.take() == "(end)");
}

// STDFILE-9: A stop returns while a line waits for room. The reader exits once
// the output, like the connector, lets the waiting line go.
void a_stop_while_a_line_waits() {
    const Folder folder;
    const std::string name = folder.file("events");
    write(name, "a\nb\nc\n");
    OneLine output;
    {
        FileReader reader(named(name), output);
        reader.start();
        output.wait_until_a_line_waits();
        reader.stop();
        CHECK(is_open(name));
        output.close();
    }
    CHECK(!is_open(name));
    CHECK(output.take() == "a");
    CHECK(output.offered == 2);  // `c` is not given after the stop
}

// A stop ends the wait between two looks, however long that is.
void a_stop_while_the_reader_waits() {
    const Folder folder;
    Signal looked;
    Trace trace(looked);
    FileReaderOptions options = named(folder.file("events"));
    options.follow = true;
    options.look_every = std::chrono::hours(24);
    options.on_event = [&](FileEvent, std::uint64_t) { looked.say(); };
    {
        FileReader reader(options, trace);
        reader.start();
        looked.wait();
    }
    CHECK((trace.given == Given{"[connecting]"}));
}

// A reset starts the same reader again after its failure: from byte zero, with no error.
void a_failed_reader_starts_again() {
    const Folder folder;
    const std::string name = folder.file("events");
    write(name, "a\n\xFF\n");
    Signal first;
    Signal second;
    // The first run's last thing says `first`, and the second's says `second`.
    class Twice : public Trace {
    public:
        Twice(Signal& first, Signal& second) : Trace(second), first_(first) {}
        void failed(const FileFailure& failure) override {
            if (std::exchange(again_, true)) return Trace::failed(failure);
            given.push_back("err " + failure.code);
            first_.say();
        }

    private:
        Signal& first_;
        bool again_ = false;
    } trace(first, second);
    {
        FileReader reader(named(name), trace);
        reader.start();
        first.wait();
        CHECK(!is_open(name));
        reader.stop();
        write(name, "b\n");
        reader.start();
        second.wait();
    }
    CHECK((trace.given == Given{"[connected]", "ok a", "err std.file.encoding", "[connected]",
                                "ok b", "end", "[not_connected]"}));
}

void a_reader_that_never_starts() {
    Signal over;
    Trace trace(over);
    { FileReader reader(named("none"), trace); }
    {
        FileReader reader(named("none"), trace);
        reader.stop();
    }
    CHECK(trace.given.empty());
}

// Restarting a followed reader when the file is absent resets offset to zero (hgl_std#122).
void a_restarted_reader_waits_at_offset_zero() {
    const Folder folder;
    const std::string name = folder.file("events");
    write(name, "a\n");

    Signal first_closed;
    Signal second_absent;
    Trace trace(second_absent);
    std::string absent_event;
    FileReader* running = nullptr;

    FileReaderOptions options = named(name);
    options.follow = true;
    options.look_every = std::chrono::milliseconds(0);
    options.on_event = [&](FileEvent event, std::uint64_t offset) {
        if (event == FileEvent::end) {
            running->stop();
        } else if (event == FileEvent::closed) {
            first_closed.say();
        } else if (event == FileEvent::absent) {
            absent_event = text_of(event, offset);
            running->stop();
            second_absent.say();
        }
    };
    {
        FileReader reader(options, trace);
        running = &reader;
        reader.start();
        first_closed.wait();
        fs::remove(name);
        reader.start();
        second_absent.wait();
    }
    CHECK(absent_event == "absent 0");
    CHECK((trace.given == Given{"[connected]", "ok a", "[connecting]"}));
}

// Stopping the reader suppresses later status calls (hgl_std#122).
void a_stop_suppresses_later_status() {
    // A stop from `opened` precedes `connected`.
    {
        const Folder folder;
        const std::string name = folder.file("events");
        write(name, "a\n");
        CHECK((follow(named(name), {{"opened 0"}}) == Given{}));
    }

    // A stop while `end()` blocks precedes `not_connected` when `end()` returns.
    {
        const Folder folder;
        const std::string name = folder.file("events");
        write(name, "a\n");

        Signal in_end;
        Signal release_end;
        class BlockInEnd : public FileOutput {
        public:
            BlockInEnd(Signal& entered, Signal& release) : entered_(entered), release_(release) {}

            void line(std::string&& text) override { given.push_back("ok " + text); }
            void end() override {
                given.push_back("end");
                entered_.say();
                release_.wait();
            }
            void failed(const FileFailure& failure) override {
                given.push_back("err " + failure.code);
            }
            void status(FileStatus status) override {
                given.push_back(status == FileStatus::connecting  ? "[connecting]"
                                : status == FileStatus::connected ? "[connected]"
                                                                  : "[not_connected]");
            }

            Given given;

        private:
            Signal& entered_;
            Signal& release_;
        } output(in_end, release_end);

        {
            FileReader reader(named(name), output);
            reader.start();
            in_end.wait();
            reader.stop();
            release_end.say();
        }
        CHECK((output.given == Given{"[connected]", "ok a", "end"}));
    }
}

}  // namespace

int main() {
    check_1_read_once();
    follow_a_static_file_with_zero_reported_size();
    follow_a_static_file_of_any_filesystem();
    follow_two_cuts_and_two_appends();
    follow_a_file_with_new_text_at_each_read();
    follow_a_file_that_tells_no_size_and_grows();
    follow_a_static_file_that_tells_too_little();
    follow_a_cut_right_after_a_read();
    follow_a_cut_between_two_sizes();
    a_size_that_fails_after_a_read();
    follow_a_cut_before_a_fast_append();
    follow_a_cut_during_the_first_read();
    follow_probe_failure();
    read_on_the_callers_thread();
    a_file_that_grows_is_read_to_the_size_it_had();
    a_file_that_grows_and_is_cut_back_ends();
    read_once_a_file_that_is_cut();
    read_once_ends_early_inside_a_line();
    read_once_a_file_that_tells_too_little();
    read_once_a_file_with_zero_reported_size();
    failure_to_open();
    failure_to_read();
    checks_2_to_6_follow();
    check_7_follow_a_name_no_file_has();
    check_8_a_line_that_is_not_utf8();
    check_9_a_line_has_a_limit();
    check_10_a_line_end_and_a_character_in_two_appends();
    follow_while_the_name_is_absent();
    follow_a_file_that_is_cut_and_replaced();
    follow_through_two_replacements();
    follow_to_a_replacement_that_fails();
    follow_draining_failure_releases_replacement();
    follow_replacement_fstat_failure();
    a_full_queue_drops_no_line();
    a_stop_while_a_line_waits();
    a_stop_while_the_reader_waits();
    a_failed_reader_starts_again();
    a_restarted_reader_waits_at_offset_zero();
    a_stop_suppresses_later_status();
    a_reader_that_never_starts();
    if (failures != 0) {
        std::fprintf(stderr, "file_reader: %d checks failed\n", failures);
        return 1;
    }
    std::puts("file_reader: all checks passed");
    return 0;
}
