# std.socket

Status: STDSOCKET-1 to STDSOCKET-16, proposed. The owner settled a TCP socket
that reads and writes, the client first
([hgl_std#1, comments 110248](https://hg-linux192.tail30a992.ts.net/forge/hhenson/hgl_std/issues/1#issuecomment-110248) (8) and
[110489](https://hg-linux192.tail30a992.ts.net/forge/hhenson/hgl_std/issues/1#issuecomment-110489)), the name `tcp_shutdown`
([hgl_std#39, comment 122440](https://hg-linux192.tail30a992.ts.net/forge/hhenson/hgl_std/issues/39#issuecomment-122440)),
and bytes both ways, in place of lines of text
([hgl_std#87](https://hg-linux192.tail30a992.ts.net/forge/hhenson/hgl_std/issues/87), 2026-12-24). The module
has the form with lines until part 2 of that issue lands.

`std.socket` is the contract page of the module (STD-16): a TCP client that
receives and sends bytes.

This client sends back what it receives.

```hgl
module examples.echo

use std.socket::{tcp_received, tcp_send}

export fn echo() { tcp_send(not_null(ok_value(tcp_received()))) }
```

```hgl
application examples.echo.live

use examples.echo::{echo}
use std.socket::{tcp_client, tcp_client_service}

bind tcp_client_service
bind tcp_client{host: "localhost", port: 9000}

run echo()
```

| Declaration | Is |
| --- | --- |
| `feed tcp_received() -> result<bytes?, error>` | The bytes received, a piece at a time, then `ok(null)` for the end, or one `err` |
| `publish tcp_send(data: bytes)` | Sends bytes |
| `publish tcp_shutdown(finished: bool)` | Ends the program's side |
| `adaptor tcp_client_service` | Serves the three over `tcp_connection` |
| `channel tcp_connection(send: atomic<TcpOutput>) -> result<bytes?, error>` | The connection itself. A test binds an adaptor of its own for it |
| `struct TcpOutput`, with `data: list<bytes>` and `shutdown: bool` | What the program sends in one cycle |

A program answers what it receives through `tcp_received` and `tcp_send`: that
loop passes through the channel, which is allowed (SVC-39). With the channel
alone the reply would depend on the channel's own result, and no source text
writes that loop in one adaptor (TIME-2).

## Lines and messages

A socket knows no line and no message. The module `std.framing`, proposed as
part 3 of hgl_std#87, finds them in any stream of bytes. It is HGL and needs
no socket, so its tests need none.

```hgl
export fn lines{max_line_length: i64 = 1_048_576}(data: result<bytes?, error>) -> result<list<str>?, error>
```

Each tick of `lines` holds the lines that one piece completed, in order. They
come together because a cycle for each would leave the rest waiting in the
program, with no limit, while the client reads on (CSVC-3). This client
answers each `PING` line with `PONG`.

```hgl
module examples.ping

use std.framing::{lines}
use std.socket::{tcp_received, tcp_send}

fn reply(received: result<list<str>?, error>) -> bytes {
    when is_ok(received) && received.value != null {
        var answer = ""
        for line in received.value { if line == "PING" { answer = answer + "PONG\n" } }
        if answer != "" { return convert<bytes>(answer) }
    }
}

export fn answer() { tcp_send(reply(lines(tcp_received()))) }
```

## Natives

```hgl
export native adaptor tcp_client{
    host: str, port: i64, connect_timeout: duration = 30s,
    keep_alive: duration? = 15s,
    max_receive_size: i64 = 8_192, max_unsent: i64 = 8_388_608,
} serves tcp_connection
```

An exception to STD-2, agreed by the owner: core has no operation that opens a
connection, and HGL over core cannot write one.

## Rules

**Receiving**
- **STDSOCKET-1.** `tcp_received` gives the bytes the other side sends, in the order they arrive, as `ok(data)`. Each piece comes in a cycle of its own and has from 1 to `max_receive_size` bytes, 8,192 by default. A setting below 1 counts as 1. Where a piece ends says nothing about the other side's writes: a message can come in several pieces, one piece can hold several messages, and a piece can end inside a UTF-8 character.
- **STDSOCKET-2.** With `max_pending` pieces waiting, the client stops reading, and TCP slows the other side. No byte is dropped. So about `max_pending` times `max_receive_size` bytes can wait in the program, 78 MiB by default. `bind{max_pending: 100} tcp_client{…}` lowers that.

**Sending**
- **STDSOCKET-3.** Each tick of `tcp_send` writes the bytes it is given and adds nothing. Equal bytes are written again. Empty bytes do nothing.
- **STDSOCKET-4.** The values of one caller are written in order. Between two callers in one cycle no order is promised, but each value is written whole, with no other inside it.
- **STDSOCKET-5.** A cycle never waits for the network, so bytes not yet written wait in a queue. Bytes sent before the connection is up wait there too. A send that would make more than `max_unsent` bytes wait, 8 MiB by default, fails the connection with `std.socket.unsent_limit`, so one value larger than that always does. A negative limit counts as 0. No byte is dropped in silence.
- **STDSOCKET-6.** Sending gives no receipt (SVC-18). To know that everything arrived, call `tcp_shutdown(true)` and wait for the other side's `ok(null)`, where the protocol has the other side close in reply.

**Connecting**
- **STDSOCKET-7.** The client connects once, when the run starts, and tries each address of `host` in turn. An address that does not answer has an equal share of the time left, so those after it are tried too. If none accepts within `connect_timeout`, it gives one `err` with `std.socket.connect`. The time counts from the start of the run and covers the search for the address of `host`. At zero or less, the connection fails at once.
- **STDSOCKET-8.** It does not reconnect, and neither does a socket in Python, Rust or Java. It can be added as a setting later.

**Closing.** Each side ends its own direction, as TCP does.
- **STDSOCKET-9.** When the other side ends, one `ok(null)` comes after its last bytes. The program can still send.
- **STDSOCKET-10.** `tcp_shutdown(true)` ends the program's side once every waiting byte is written. Bytes still arrive until the other side ends. Bytes sent afterwards fail with `std.socket.write`.
- **STDSOCKET-11.** The connection closes when both sides have ended, or when the run ends. The end of a run does not wait, so bytes not yet written are lost.

**Failure**
- **STDSOCKET-12.** A failure gives one `err(e)`, after the bytes received before it. Nothing follows, and later sends are dropped. After `ok(null)` an `err(e)` can still come: `std.socket.write` where a later write fails, the connection breaks, or the other host no longer answers (STDSOCKET-16).

  | Code | When |
  | --- | --- |
  | `std.socket.connect` | The host is not found, nothing accepts in time, or `port` is not from 1 to 65535 |
  | `std.socket.read`, `std.socket.write` | The connection breaks, the other host no longer answers (STDSOCKET-16), or bytes are sent after `tcp_shutdown` |
  | `std.socket.unsent_limit` | More than `max_unsent` bytes wait to be written |

**Other**
- **STDSOCKET-13.** The channel's status is `connecting`, `connected`, and `not_connected` once both sides have ended. A failure ends the client with a terminal `failed` and the same error (CSVC-40).
- **STDSOCKET-14.** Small values are sent at once (`TCP_NODELAY`), as asyncio does. There is no TLS.
- **STDSOCKET-15.** It runs in real time only (SVC-28). A second connection has a path of its own, as a second file has (STDFILE-11).
- **STDSOCKET-16.** The client finds out when the other host is gone, also where the program only receives. When nothing has arrived for `keep_alive`, 15 seconds by default, it asks the other host's system, and asks again after each further `keep_alive`. The system there answers by itself, so a program that is only quiet is no failure. After nine questions without an answer the connection is broken: ten times `keep_alive` after the last sign of life, 2.5 minutes by default, the program gets `std.socket.read`, or `std.socket.write` where `ok(null)` came before.
  - `keep_alive: null` asks nothing. At zero or less, the connection fails at once with `std.socket.connect`.
  - The time is rounded up to whole seconds, and is at most 32,767 of them.
  - While bytes that were sent are not yet confirmed, nothing is asked, and the system's own limit holds: 13 to 30 minutes on Linux.
