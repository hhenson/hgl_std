# std.file

Status: STDFILE-1 to STDFILE-16, proposed, but for what a rule marks as agreed.
The owner agreed the stream, the native and the unfinished line on 2026-12-22
([hgl_std#1, comment 110248](https://hg-linux192.tail30a992.ts.net/forge/hhenson/hgl_std/issues/1#issuecomment-110248), 9 to 11),
and the name `max_line_length`
([hgl_std#39, comment 122440](https://hg-linux192.tail30a992.ts.net/forge/hhenson/hgl_std/issues/39#issuecomment-122440)).
The owner agreed `read_lines` on 2027-01-01
([hgl_std#215](https://hg-linux192.tail30a992.ts.net/forge/hhenson/hgl_std/issues/215)).
The module is in [std.file](../hgl/std/file.hgl), its natives in
[the part `native`](../hgl/std/file/native.hgl), and its tests are in
[tests/file.hgl](../tests/file.hgl) and
[tests/file_live.hgl](../tests/file_live.hgl).

`std.file` is the contract page of the module (STD-16). It gives the lines of a
file, read once or followed.

| Declaration | Gives |
| --- | --- |
| `feed file_lines() -> result<str?, error>` | Each line, then `ok(null)` for the end, or one `err` |
| `adaptor file_service serves file_lines` | `file_lines` from what `file_input` receives |
| `channel file_input() -> result<str?, error>` | What a reader gives. A test binds an adaptor of its own for it |
| `const fn read_lines{max_line_length: i64 = 1_048_576}(file_name: str) -> result<list<str>, error>` | Every line of a file, read where it is called. Compare Python `readlines`, NumPy `loadtxt` |

## Natives

```hgl
export native adaptor file_reader{
    file_name: str, follow: bool = false, max_line_length: i64 = 1_048_576,
} serves file_input

struct FileLines {
    lines: list<str>
    code: str?
    message: str
}

native const fn read_file_lines(file_name: str, max_line_length: i64) -> FileLines
```

An exception to STD-2, agreed by the owner: core has no operation that reads a
file, and HGL over core cannot write one. A provider reads the file on a thread
of its own and offers each line to the channel. `read_file_lines` is private and
does the work of `read_lines` on the thread that calls it.

## Rules

- **STDFILE-1.** `file_lines` gives the lines of one file in order, each as `ok(text)` in a cycle of its own. An equal line ticks again.
- **STDFILE-2.** A line ends at LF. The LF is removed, and a CR directly before it. Nothing else is: a byte-order mark stays. A blank line is `ok("")`.
- **STDFILE-3.** By default the file is read once, from byte zero to the size that it had when it was opened. Lines that are added after that are not given, so a file that grows has an end too. **Proposed:** a file whose size is no count of its bytes, such as zero for a file under `/proc` that has some, is read until it has no more. Past the size of the opening, each read counts only if the file's size, modification time and status-change time are still those of the opening. If one is not, that read is dropped and the file ends there with `ok(null)`. Up to the size of the opening, a file that is seen to be smaller than that size was cut: that read is dropped and the file ends there too. A change of metadata alone, such as of the permissions, moves the status-change time and so ends it too; the access time is not looked at. **Proposed:** lines added to any file are kept out as far as these three show the change. A file that is cut and has grown back to the size of the opening, or past it, before the next look is not noticed. An addition that is cut off again, back to the old size, within the clock tick of the file's last change before the opening leaves all three as they were, and its lines can be given. Text after the last LF is a last line. **Proposed:** where a change ends the file early, such text may be a part of a line and is dropped. It is given only where the read stopped at the size of the opening and that size divides no character. Then comes one `ok(null)`, and nothing after it. An empty file gives `ok(null)` alone.
- **STDFILE-4.** With `follow: true` the reader is silent at the end of the file and gives lines as they are appended. It keeps an unfinished line until its LF arrives. It never gives `ok(null)`.
- **STDFILE-5.** Following is by name. **Agreed (HPH, 2026-12-21):** when a new file has the name, the old one is read to its end, late writes included, and then the new one from byte zero. Later writes to the old file are ignored. **Agreed (22 December):** an unfinished line at the end of the old file is dropped. **That line is lost, and nothing reports it.** The reason to drop it is that it may be half a value, `10` of `101.5`.
- **STDFILE-6.** **Agreed (HPH, 2026-12-21):** when the file is seen to be shorter than what was read, reading restarts at byte zero. **Agreed (22 December):** the unfinished line is dropped. A file that shrinks and grows back between two looks is not noticed. **Proposed:** a size that is no count of the bytes, such as zero for a file under `/proc` that has some, is no sign of a shorter file while it stays below what was read without falling and there is still a byte where the last one was read. It is a sign where the modification time has changed since the opening or the last restart and the last bytes read, at most 256, are no longer there. A change of the size alone, or of the status-change time alone (as with permissions), is none: checking only the modification time avoids restarting a generated file on a metadata change, at the cost of not noticing a rewrite whose modification time stays that of the opening or last restart, whether within one clock tick or restored across ticks, even when the status-change time changes. A rewrite that leaves the same bytes in those last positions is not noticed either. And a file whose text in those positions and modification time both change without a cut, as one that is made for each read may, is read again from byte zero: lines that STDFILE-4 gave before are then given again.
- **STDFILE-7.** With `follow: true`, a name that no file has is waited for in silence, at the start too. Without it, that is a failure.
- **STDFILE-8.** A failure gives one `err(e)`, after every complete line before it, and nothing follows. This holds when following too: one bad line ends the feed.

  | Code | When |
  | --- | --- |
  | `std.file.open` | The file is missing (without `follow`), unreadable, or not a regular file |
  | `std.file.read` | A read fails |
  | `std.file.encoding` | A line is not UTF-8 |
  | `std.file.line_length` | A line is longer than `max_line_length` bytes, its line end not counted. A negative limit counts as 0 |

  Proposed: the message names the file. For the last two it gives the line's number, from 1, and at most 200 bytes of its text: around the first wrong byte for `std.file.encoding`, with dots for what is left out, and the start of the line for `std.file.line_length`. A byte that is not UTF-8 is written `\xFF`. The start of a character at a cut is left out.

- **STDFILE-9.** The end of the file does not end the run. A real-time run ends at its `end` or `length`, or when its host stops it (CRUN-2). Nothing is published once it stops.
- **STDFILE-10.** No line is dropped to keep up: with `max_pending` lines waiting, the reader waits for room (CSVC-2). How soon an appended line is seen is not promised.
- **STDFILE-11.** A second file has a path of its own: `bind file_service at "fills"`, `bind file_reader{file_name: "fills.txt"} at "fills"`, read as `file_lines{path: "fills"}()`. A file name is fixed in the application's source: what starts an application cannot replace an option of a `bind` (SVC-11).
- **STDFILE-12.** The channel's status is `connecting` while the reader waits for a file, `connected` while one is open, and `not_connected` after `ok(null)`. After `err(e)` the reader ends itself with a terminal `failed` and the same error (CSVC-40). A status can arrive before lines that still wait, so `file_service` does not use it.
- **STDFILE-13.** It runs in real time only. Under `eval` the native reader fails admission (SVC-28), so a test binds an HGL stand-in for `file_input`.
- **STDFILE-14.** Proposed. `read_lines` reads a file once, from byte zero to its end as STDFILE-3 has it, and gives its lines by STDFILE-2. Lines that are added after the file was opened are not in the result, within what STDFILE-3 can detect. A file whose size is no count of its bytes is read past that size, and ends early where STDFILE-3 says so: the result is then `ok` with the lines up to there, and an unfinished line is dropped as STDFILE-3 has it. Text after the last LF is a last line, and an empty file gives no line. It does not wait for a file or follow one.
- **STDFILE-15.** Proposed. A failure of `read_lines` is an `err` with a code of STDFILE-8, and never ends the run. Its message is that of STDFILE-8. None of the lines before it is given.
- **STDFILE-16.** Proposed. Called before the run, its lines are a constant of the run (STD-56). On a connection it is its lift (FN-6): the file is read at each tick of an input, and the run waits for it. It runs in simulation too, and reads the file as it is then, not as it was at the simulated time. So it is for files that do not change. A file whose content changes while the graph runs, or between a run and its replay, is live data and comes in through `file_lines` (STD-55).

## Example

```hgl
module examples.tail

use std.file::{file_lines}

/** The text of each line. Silent at the end of the file and on a failure. */
fn text_of(line: result<str?, error>) -> str {
    when is_ok(line) && line.value != null { return line.value }
}

export fn lines() -> str => text_of(file_lines())
```

```hgl
application examples.tail.live

use examples.tail::{lines}
use std.file::{file_reader, file_service}

inject run_config{length: 5s}
bind file_service
bind file_reader{file_name: "events.txt"}

run lines()
```

The application needs `length`: a program has no way yet to stop its own run at
the end of the file (hgl_core#400).
