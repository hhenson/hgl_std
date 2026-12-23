# std.socket

Status: STDSOCKET-1 to STDSOCKET-16, proposed. The owner settled a TCP socket
that reads and writes, lines of text both ways, and the client first
([hgl_std#1, comments 110248](https://hg-linux192.tail30a992.ts.net/forge/hhenson/hgl_std/issues/1#issuecomment-110248) (8) and
[110489](https://hg-linux192.tail30a992.ts.net/forge/hhenson/hgl_std/issues/1#issuecomment-110489)), and the names `tcp_shutdown`
and `max_line_length`
([hgl_std#39, comment 122440](https://hg-linux192.tail30a992.ts.net/forge/hhenson/hgl_std/issues/39#issuecomment-122440)).

**Not in the library yet:** `tcp_received`, `tcp_send`, `tcp_shutdown` and
`tcp_client_service` ([hgl_std#69](https://hg-linux192.tail30a992.ts.net/forge/hhenson/hgl_std/issues/69)). The library
has the channel `tcp_lines`, the struct `TcpOutput` and the native `tcp_client`.

`std.socket` is the contract page of the module (STD-16): a TCP client that
receives and sends lines.

This client answers each `PING` line with `PONG`.

```hgl
module examples.ping

use std.socket::{tcp_received, tcp_send}

fn reply(line: result<str?, error>) -> str {
    when is_ok(line) && line.value == "PING" { return "PONG" }
}

export fn answer() { tcp_send(reply(tcp_received())) }
```

```hgl
application examples.ping.live

use examples.ping::{answer}
use std.socket::{tcp_client, tcp_client_service}

bind tcp_client_service
bind tcp_client{host: "localhost", port: 9000}

run answer()
```

| Declaration | Is |
| --- | --- |
| `feed tcp_received() -> result<str?, error>` | Each line received, then `ok(null)` for the end, or one `err` |
| `publish tcp_send(line: str)` | Sends a line |
| `publish tcp_shutdown(finished: bool)` | Ends the program's side |
| `adaptor tcp_client_service` | Serves the three over `tcp_lines` |
| `channel tcp_lines(send: atomic<TcpOutput>) -> result<str?, error>` | The connection itself. A test binds an adaptor of its own for it |
| `struct TcpOutput`, with `lines: list<str>` and `shutdown: bool` | What the program sends in one cycle |

A program answers what it receives through `tcp_received` and `tcp_send`: that
loop passes through the channel, which is allowed (SVC-39). With the channel
alone the reply would depend on the channel's own result, and no source text
writes that loop in one adaptor (TIME-2).

## Natives

```hgl
export native adaptor tcp_client{
    host: str, port: i64, connect_timeout: duration = 30s,
    keep_alive: duration? = 15s,
    max_line_length: i64 = 1_048_576, max_unsent: i64 = 10_000,
} serves tcp_lines
```

An exception to STD-2, agreed by the owner: core has no operation that opens a
connection, and HGL over core cannot write one.

## Rules

**Receiving**
- **STDSOCKET-1.** `tcp_received` gives each line the other side sends, as `ok(text)`, in a cycle of its own. Line ends and blank lines are as in `std.file` (STDFILE-2).
- **STDSOCKET-2.** With `max_pending` lines waiting, the client stops reading, and TCP slows the other side. No line is dropped.

**Sending**
- **STDSOCKET-3.** Each tick of `tcp_send` writes the text and then LF. For CRLF, end the text with `\r`. A text that contains LF arrives as several lines.
- **STDSOCKET-4.** The lines of one caller are sent in order. Between two callers in one cycle no order is promised.
- **STDSOCKET-5.** A cycle never waits for the network, so lines not yet written wait in a queue. A line sent before the connection is up waits there too. A send that would make more than `max_unsent` lines wait, 10,000 by default, fails the connection with `std.socket.unsent_limit`. A negative limit counts as 0. No line is dropped in silence.
- **STDSOCKET-6.** Sending gives no receipt (SVC-18). To know that everything arrived, call `tcp_shutdown(true)` and wait for the other side's `ok(null)`, where the protocol has the other side close in reply.

**Connecting**
- **STDSOCKET-7.** The client connects once, when the run starts, and tries each address of `host` in turn. An address that does not answer has an equal share of the time left, so those after it are tried too. If none accepts within `connect_timeout`, it gives one `err` with `std.socket.connect`. The time counts from the start of the run and covers the search for the address of `host`. At zero or less, the connection fails at once.
- **STDSOCKET-8.** It does not reconnect, and neither does a socket in Python, Rust or Java. It can be added as a setting later.

**Closing.** Each side ends its own direction, as TCP does.
- **STDSOCKET-9.** When the other side ends, unfinished text is a last line, and then comes one `ok(null)`. The program can still send.
- **STDSOCKET-10.** `tcp_shutdown(true)` ends the program's side once every waiting line is written. Lines still arrive until the other side ends. A line sent afterwards fails with `std.socket.write`.
- **STDSOCKET-11.** The connection closes when both sides have ended, or when the run ends. The end of a run does not wait, so lines not yet written are lost.

**Failure**
- **STDSOCKET-12.** A failure gives one `err(e)`, after every complete line received before it. Nothing follows, and later sends are dropped. After `ok(null)` an `err(e)` can still come: `std.socket.write` where a later write fails, the connection breaks, or the other host no longer answers (STDSOCKET-16).

  | Code | When |
  | --- | --- |
  | `std.socket.connect` | The host is not found, nothing accepts in time, or `port` is not from 1 to 65535 |
  | `std.socket.read`, `std.socket.write` | The connection breaks, the other host no longer answers (STDSOCKET-16), or a line is sent after `tcp_shutdown` |
  | `std.socket.unsent_limit` | More than `max_unsent` lines wait to be written |
  | `std.socket.encoding` | A received line is not UTF-8 |
  | `std.socket.line_length` | A received line is longer than `max_line_length` bytes, its line end not counted. A negative limit counts as 0 |

**Other**
- **STDSOCKET-13.** The channel's status is `connecting`, `connected`, and `not_connected` once both sides have ended. A failure ends the client with a terminal `failed` and the same error (CSVC-40).
- **STDSOCKET-14.** Small lines are sent at once (`TCP_NODELAY`), as asyncio does. There is no TLS.
- **STDSOCKET-15.** It runs in real time only (SVC-28). A second connection has a path of its own, as a second file has (STDFILE-11).
- **STDSOCKET-16.** The client finds out when the other host is gone, also where the program only receives. When nothing has arrived for `keep_alive`, 15 seconds by default, it asks the other host's system, and asks again after each further `keep_alive`. The system there answers by itself, so a program that is only quiet is no failure. After nine questions without an answer the connection is broken: ten times `keep_alive` after the last sign of life, 2.5 minutes by default, the program gets `std.socket.read`, or `std.socket.write` where `ok(null)` came before.
  - `keep_alive: null` asks nothing. At zero or less, the connection fails at once with `std.socket.connect`.
  - The time is rounded up to whole seconds, and is at most 32,767 of them.
  - While text that was sent is not yet confirmed, nothing is asked, and the system's own limit holds: 13 to 30 minutes on Linux.
