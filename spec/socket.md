# std.socket

Status: STDSOCKET-1 to STDSOCKET-29, proposed. The owner agreed the design on
2026-12-24 ([hgl_std#88, comments 161936](https://hg-linux192.tail30a992.ts.net/forge/hhenson/hgl_std/issues/88#issuecomment-161936) and
[161986](https://hg-linux192.tail30a992.ts.net/forge/hhenson/hgl_std/issues/88#issuecomment-161986)):
a service that wraps one channel for client and server, push-back as a message,
and an end that is a mark on the last piece.

`std.socket` is the contract page of the module (STD-16): TCP connections that
a program opens, and those that others open to it, as many as it likes and at
any time of the run.

This server sends back what it receives. Each connection that comes in has its
own copy of `echo`.

```hgl
module examples.echo_server

use std.socket::{TcpAddress, TcpOutput, TcpPause, TcpStream, tcp_listen, tcp_pause, tcp_pressure, tcp_received, tcp_send}

/** The handler of one stream: sends back what comes, and ends when the other side ends. */
export fn echo(stream: TcpStream) {
    let piece = ok_value(tcp_received(stream))
    tcp_send(TcpOutput(stream: stream, data: piece.data, last: piece.last))
    tcp_pause(TcpPause(stream: stream, paused: tcp_pressure(stream)))
}

export fn serve(const on: TcpAddress) { map(echo, tcp_listen(on).streams) }
```

```hgl
application examples.echo_server.live

use examples.echo_server::{serve}
use std.socket::{TcpAddress, tcp_service, tcp_sockets}

bind tcp_service
bind tcp_sockets

run serve(TcpAddress(host: "0.0.0.0", port: 9000))
```

A client uses the same handler:

```hgl
module examples.echo_client

use examples.echo_server::{echo}
use std.socket::{TcpAddress, tcp_connect}

export fn call(to: atomic<TcpAddress>) { echo(ok_value(tcp_connect(to).outcome)) }
```

## What a program uses

| Declaration | Is |
| --- | --- |
| `native type TcpStream`, with the property `peer: TcpAddress` | One connection, whichever side opened it |
| `struct TcpAddress`, with `host: str` and `port: i64` | Another host, or this one, and a port of it |
| `subscribe tcp_listen(on: atomic<TcpAddress>) -> TcpListener` | The connections that come in at an address |
| `struct TcpListener`, with `streams: dict<i64, TcpStream>` and `failure: error` | The streams that came in and are not over, and why the address cannot be listened at |
| `request tcp_connect{timeout: duration = 30s}(to: atomic<TcpAddress>) -> response<atomic<TcpAddress>, TcpStream>` | Opens a connection |
| `subscribe tcp_received(stream: TcpStream) -> result<TcpPiece, error>` | What the other side sends, a piece at a time, or one `err` |
| `struct TcpPiece`, with `data: bytes` and `last: bool` | One piece. `last: true` is the other side's end |
| `publish tcp_send(output: TcpOutput)` | Sends bytes, and ends the program's side |
| `struct TcpOutput`, with `stream: TcpStream`, `data: bytes` and `last: bool` | One piece to send |
| `subscribe tcp_pressure(stream: TcpStream) -> bool` | Whether the other side is behind |
| `publish tcp_pause(pause: TcpPause)` | Holds a stream back |
| `struct TcpPause`, with `stream: TcpStream` and `paused: bool` | Which stream, and whether |
| `publish tcp_close(stream: TcpStream)` | Closes both ways at once |
| `adaptor tcp_service` | Serves all of these over `tcp_channel` |

`data` is empty and `last` is `false` where a program leaves them out.

## Natives

```hgl
export native type TcpStream { peer: TcpAddress }
export native const fn tcp_stream(number: i64, peer: TcpAddress) -> TcpStream
native const fn number_of(stream: TcpStream) -> i64

export native adaptor tcp_sockets{
    connect_timeout: duration = 30s,
    keep_alive: duration? = 15s,
    max_connections: i64 = 1_000,
    max_queued_bytes: i64 = 4_194_304,
    pressure_high_mark: i64 = 4_194_304,
    pressure_low_mark: i64 = 2_097_152,
    max_unsent: i64 = 8_388_608,
    pool: BufferPool? = null,
} serves tcp_channel
```

Exceptions to STD-2, agreed by the owner: core has no operation that opens a
connection, and HGL over core cannot write one. `tcp_stream` is for the
module's adaptor and for tests: no call of a native type's name makes one
(NATIVE-6).

## Rules

**Streams**
- **STDSOCKET-17.** A `TcpStream` is one connection. `stream.peer` is the other side: the address that was given to `tcp_connect`, or the one that a connection came from. Two streams are equal only where they are one connection. A run never gives a stream twice, so nothing that comes late reaches a newer connection.
- **STDSOCKET-7.** `tcp_connect(to)` opens a connection at each tick of `to`, and answers at once with its stream, before the connection is up. It tries each address of `host` in turn. An address that does not answer has an equal share of the time left, so those after it are tried too. If none accepts within `connect_timeout`, the stream gives one `err` with `std.socket.connect`. The time counts from the tick and covers the search for the address of `host`. At zero or less, each connection fails at once. The `timeout` of the request is the language's own (SVC-7) and does not limit the connecting: `connect_timeout` does.
  - **Agreed.** Every connection request keeps its own reply, including a refusal. Outstanding replies accumulate until the program takes them or memory runs out.
  - **Proposed.** So it does where the socket is stopped and started again in a run.
- **STDSOCKET-8.** A stream does not reconnect, and neither does a socket in Python, Rust or Java. A new tick of `to` opens a new stream.
- **STDSOCKET-18.** `tcp_listen(on)` listens as long as something calls it for that address. `streams` gains an entry for each connection that comes in, and loses it when the stream is over. Its key is a number that says nothing. If the address cannot be listened at, `failure` holds an error with `std.socket.listen`, and `streams` stays empty. It tries again when a call for that address comes after all have gone.
- **STDSOCKET-19.** Nothing is read from a stream before something calls `tcp_received` for it, so no byte is lost at the start. TCP itself has made a connection by the time it is in `streams`. `tcp_close` refuses it.

**Receiving**
- **STDSOCKET-1.** `tcp_received(stream)` gives the bytes that the other side sends, in the order they arrive, as `ok(TcpPiece)`. Two pieces of one stream never come in one cycle; pieces of two streams can. Each has at least one byte, but for an end that comes alone (STDSOCKET-9). A piece ticks both its fields, so `last` ticks `false` with each piece before the end. How long a piece is, is the socket's affair, and no program may rely on it. Where one ends says nothing about the other side's writes: a message can come in several pieces, one piece can hold several messages, and a piece can end inside a UTF-8 character.
- **STDSOCKET-2.** What a program does not take in time is held back without a message. One piece of a stream, of at most 256 KiB, waits for the program at a time, and what comes after it waits in the socket. While `max_queued_bytes` of a stream, 4 MiB by default, are read and not yet through a cycle, the socket reads no more of it, and TCP slows its other side. No byte is dropped, and no other stream waits for it. During a long graph cycle the socket keeps writing to other streams and reading each up to its own limit. What the program keeps after the cycle does not count.
- **STDSOCKET-9.** When the other side ends, `last: true` comes once: with its last bytes, or on a piece with none. The program can still send. Only an `err` can follow (STDSOCKET-12).
- **STDSOCKET-20.** What starts to receive a stream that is already over gets one `err` with `std.socket.closed`. A second reader of a stream gets its last piece first (SVC-37).

**Sending**
- **STDSOCKET-3.** Nothing is sent before `stream`, `data` and `last` each have a value. From then on each tick of `data` is sent once, with the value that `last` has then, and nothing is added. Equal bytes are sent again. Empty bytes send nothing. Where `data` ticks more than once before all three have a value, only its last value is sent, when the third comes. So a program that needs each value starts from the stream, and gives `last` from the start. A new stream alone sends nothing.
- **STDSOCKET-10.** `last: true` ends the program's side, once every byte before it is written. It goes with the bytes of its cycle, or alone where `last` ticks to `true` and `data` does not. Bytes still arrive until the other side ends. Bytes sent after the end fail the stream with `std.socket.write`. A second end does nothing, and nor does `false`.
- **STDSOCKET-4.** The values of one caller are written in order. Between two callers in one cycle no order is promised, but each value is written whole, with no other inside it.
- **STDSOCKET-5.** A cycle never waits for the network, so bytes not yet written wait in a queue. Bytes sent before the connection is up wait there too. A send fails its stream with `std.socket.unsent_limit` where `max_unsent` bytes or more, 8 MiB by default, waited when the cycle began, and the program had been told in an earlier cycle: the socket's newest word on the stream is a `true`, and it has arrived, whether or not the program calls `tcp_pressure`. What the cycle itself sends does not count, so one value larger than the limit passes. An end with no bytes never fails this way. No byte is dropped in silence.
- **STDSOCKET-6.** Sending gives no receipt (SVC-18). To know that everything arrived, send `last: true` and wait for the other side's, where the protocol has the other side end in reply.

One answer, and the end with it. Nothing goes out until `answer` has a value:

```hgl
tcp_send(TcpOutput(stream: stream, data: answer, last: true))
```

A second tick of `answer` would fail the stream. A program that may end before
it has any bytes leaves `data` out, or starts it with empty bytes.

**Push-back**
- **STDSOCKET-21.** `tcp_pressure(stream)` is `true` when `pressure_high_mark` bytes, 4 MiB by default, wait to be written on the stream, and `false` when they are down to `pressure_low_mark`, 2 MiB. It is `false` at the start, and again when the stream is over. The program decides what to do about it. If the marks are crossed repeatedly before the socket can offer the first `true`, it reports that `true` once and follows it with `false` if pressure has cleared. The `true` goes ahead of the bytes: from when a stream is behind until the cycle that tells the program has ended, no new piece of any stream comes.
- **STDSOCKET-22.** While `tcp_pause` says `paused: true`, no more of the stream comes, and TCP slows its other side. The word counts from the cycle that gives it: a piece that was on its way then comes after the resume. A stream is paused while any caller says so, and a caller that goes takes its word back. An end or an `err` with no bytes before it still comes at once. With bytes before it, it comes after them.
- **STDSOCKET-23.** A program that passes on what it receives, and pauses its source in the cycle that tells it `true`, never gets `std.socket.unsent_limit` for it. One that pauses a cycle later, through a `feedback`, has no such promise: with 40 streams passed on into one, the limit was reached in some runs.
- **STDSOCKET-24.** The options must fit: `0 <= pressure_low_mark < pressure_high_mark <= max_unsent`, and `max_queued_bytes` and `max_connections` at least 1. Otherwise the run fails at its start with `numeric.out_of_range`.

If both ends of a relay send everything before they read anything, and it is
more than fits, they wait for ever, as with every push-back. After 10 seconds
in which nothing moves, a line in the log names the stream.

**Ending**
- **STDSOCKET-11.** A stream is over when both sides have ended, when it fails, or when `tcp_close` names it. The end of a run closes every stream and does not wait, so bytes not yet written are lost.
- **STDSOCKET-25.** A stream also closes by itself, once what was sent is written: when the program has used it and nothing receives it or sends on it any longer, or when the program has sent its end and nothing receives it. `tcp_pressure` and `tcp_pause` do not keep it open. A stream that the program never uses stays open, but for two cases that close at once: the answer of a `tcp_connect` that is gone, and a connection that nothing has used when its `tcp_listen` goes.
- **STDSOCKET-26.** `tcp_close(stream)` closes both ways at once. Bytes not yet written are lost.
- **STDSOCKET-27.** A stream that closes by itself or by both ends loses nothing of what was sent: the socket ends its side, then reads and drops what still comes until the other side ends, for 5 seconds at most. Where the other side takes nothing for 30 seconds, the rest is dropped, with a line in the log. A side slower than about 4 KiB a second can count as taking nothing.
- **STDSOCKET-28.** At most `max_connections` streams are open, 1,000 by default. Above it a connection that comes in waits in the operating system, and one that `tcp_connect` opens fails with `std.socket.connect`. A stream counts until the socket has closed it, and one that failed until the bytes before its failure are taken. One that was paused while a piece was on its way counts until the program has that piece, also where the stream is over. Each can hold `max_queued_bytes` that it read and `max_unsent` that wait to be written, or more where one value is longer.

**Failure**
- **STDSOCKET-12.** A failure gives one `err(e)`, after the bytes received before it. Nothing follows, and later sends are dropped. After the other side's end an `err(e)` can still come: `std.socket.write` where a later write fails, the connection breaks, or the other host no longer answers (STDSOCKET-16).

  | Code | When |
  | --- | --- |
  | `std.socket.connect` | The host is not found, nothing accepts in time, `port` is not from 1 to 65535, `max_connections` are open, or the socket stopped before it tried |
  | `std.socket.listen` | The address cannot be listened at. In `failure` of `tcp_listen` |
  | `std.socket.read`, `std.socket.write` | The connection breaks, the other host no longer answers (STDSOCKET-16), or bytes are sent after `last: true` |
  | `std.socket.unsent_limit` | `max_unsent` bytes wait to be written, and the program was told and sends on (STDSOCKET-5) |
  | `std.socket.closed` | The stream was over before anything received it (STDSOCKET-20) |

**Other**
- **STDSOCKET-13.** One status is for the whole socket, so it says nothing of one connection. It is `connected` from the start, and no failure of a connection changes it.
- **STDSOCKET-14.** Small values are sent at once (`TCP_NODELAY`), as asyncio does. There is no TLS.
- **STDSOCKET-15.** `tcp_sockets` runs in real time only (SVC-28). A test in simulation binds an adaptor of its own for `tcp_channel`.
- **STDSOCKET-16.** The socket finds out when the other host is gone, also where the program only receives. When nothing has arrived on a stream for `keep_alive`, 15 seconds by default, it asks the other host's system, and asks again after each further `keep_alive`. The system there answers by itself, so a program that is only quiet is no failure. After nine questions without an answer the connection is broken: ten times `keep_alive` after the last sign of life, 2.5 minutes by default, the stream gives `std.socket.read`, or `std.socket.write` where the other side's end came before.
  - `keep_alive: null` asks nothing. At zero or less, each connection fails at once with `std.socket.connect`.
  - The time is rounded up to whole seconds, and is at most 32,767 of them.
  - While bytes that were sent are not yet confirmed, nothing is asked, and the system's own limit holds: 13 to 30 minutes on Linux.

## The channel

Only `tcp_service` and tests use it.

```hgl
export struct TcpConnect { key: tuple<requestor_id, request_id>
    to: TcpAddress }
export struct TcpAccepted { peer: TcpAddress
    on: TcpAddress }
export struct TcpSend { stream: i64
    data: bytes
    last: bool }

/** What the program sends in one cycle. The socket does it in the order of the fields. An `i64` is a stream's number. */
export struct TcpCommands {
    attempt: i64                         # identifies this batch of new listens
    taken: set<i64>                  # the program has the piece that came after their `pause`, or will have none
    listen: list<TcpAddress>
    unlisten: list<TcpAddress>
    connect: list<TcpConnect>        # an address, with the key of its request
    receive: set<i64>                # something receives them from now on
    leave: set<i64>                  # nothing does any longer
    pause: set<i64>                  # not read, until `resume` names them
    resume: set<i64>
    send: list<TcpSend>              # with no bytes and no end: something sends on it from now on
    finish: set<i64>                 # closes, once what was sent is written
    close: set<i64>                  # closes at once
}

/** What comes back, for one stream. */
export struct TcpEvent {
    attempt: i64                         # original listen batch
    opened: atomic<TcpConnect>           # answers a `connect`, with its address and key
    accepted: atomic<TcpAccepted>        # came in: its other side, and the address it came in on
    not_listening: atomic<TcpAddress>    # no stream: this address failed, and the error is in `received`
    received: result<TcpPiece, error>
    pressure: bool
}

export channel tcp_channel(send: atomic<TcpCommands>) -> dict<i64, TcpEvent>
```

- **STDSOCKET-29.** What serves `tcp_channel` gives each stream a number, never the same one twice in a run, including across bindings.
  1. The first event of a stream has `opened` or `accepted`, and `pressure: false`. An `opened` comes before anything else that its cycle asked for.
  2. Its pieces follow in order, then the end or the error. When it is over, its key is removed, by an arrival of its own behind its last event.
  3. Where a stream fails or is over while its `pressure` is `true`, a `false` comes with that.
  4. An address that fails has a number of its own, with `not_listening` and the error, and then loses its key.
  5. It ignores the number of a stream that is over, in every field of `TcpCommands` but `taken` and `resume` (for its place among `max_connections`).
  6. Each batch of new listens has a fresh `attempt`. The channel returns it with each `accepted` or `not_listening`, even after a stop. The service drops failures and finishes unused connections from earlier attempts.
  7. One piece of a stream may come after the `pause` that names it, where it was handed over before. The service keeps it until the program resumes, with an end, an error or a removal that comes behind it. It says `resume` only once the program has that piece. Where a piece came in the cycle of the `pause` or after it, the stream counts against `max_connections` until `taken` or `resume` names it (STDSOCKET-28).
  8. A start after a stop in the same run gives `opened` for each `connect` that had none, with its key, and then the errors. A connection that had failed keeps its own error, and one that was not tried fails with `std.socket.connect`. Bytes that the socket had read and not given come before the error of their stream, by the same rules of pause and place. Those still with the system are lost.
