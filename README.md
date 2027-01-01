# HGL standard library

Optional HGL library contracts, implementations, and tests, built on the
mandatory [core](https://github.com/hhenson/hgl_core) and
[language specification](https://github.com/hhenson/hgl_spec).

[Release 2026.12.3](docs/releases/2026.12.3.md) requires HGL compiler
2026.12.18 or later, as recorded in [the library manifest](hgl.toml). With
compilers 2026.12.15 to 2026.12.17, use
[release 2026.12.2](docs/releases/2026.12.2.md).

## Find a separator in TCP data

Add the dependency to your project's `hgl.toml` and run `hgl fetch`.

```toml
[dependencies]
std = "2026.12.3"
```

Save this test as `tests/separator.hgl` in a project with `tests = ["tests"]`.
It makes one TCP piece locally, so it needs no live peer.

```hgl
module examples.separator

use std.socket::{TcpPiece}
use std.text::{find}

test separator_position {
    let piece = TcpPiece(data: convert<bytes>("é=7"))
    assert find(piece.data, convert<bytes>("=")) == 2
    assert find("é=7", "=") == 1
    assert find(piece.data, convert<bytes>(",")) == null
}
```

Run `hgl test --target hgraph` from the project root. The first `=` follows
two UTF-8 bytes but only one character. A missing separator gives `null`.
For live connections, see the [echo server and client](spec/socket.md).

## Library and tests

See the [runnable stream examples](spec/runnable-examples.md) for
`std.stream.cumulative_sum` and `std.stream.sample`.

Read the [foundation charter](spec/foundation.md). The
[library shape](spec/library.md), the [modules](spec/modules.md) and the
[first example](spec/first-example.md) are agreed (owner, 2026-12-11).

The library's HGL is in `hgl/` (STD-16): `std.stream` (`cumulative_sum`,
`sample`), `std.collection` (`group_by`, `sum`) and `std.source` (`paced`,
`every`, `timed`). Its tests are in `tests/`
(STD-29). Run them from the top of this repository, where `hgl.toml` names
both roots:

```text
hgl test --target hgraph
```

Do not name the roots as arguments: the build then has no `hgl.toml` to find
the C++ under `native/` beside, and cases that need it do not run.

A test that joins two units is an `integration_test`, which that command leaves
out:

```text
hgl test --target hgraph --integration-only
```

The release steps `tests-live`, `socket-peer` and `native-socket-live` run at
night, for a release and on manual dispatch. A release runs its steps whatever
it changed (STD-31). A pull request starts the socket
parts that use a changed file, on Linux: `socket-live-change` (the integration
tests of `std.socket` alone), `socket-peer-change` and `native-socket-live`. A
change of the provider, `tcp_sockets.cpp` or `tcp_sockets.hpp`, starts all
three, and so does one of `recipe.toml` or `tests.toml`. A change of the HGL of
`std.socket` starts the first two. The paths of
each are in [tests.toml](tests.toml). `scripts/check-paths.sh` holds a table of
changed paths and the steps that each starts. Change both together.

`scripts/socket-live` supplies peers for `tests/live/socket_peer_live.hgl.in`
and runs the HGL integration suite, or with `--socket-only` the tests of
`std.socket`. `scripts/socket-peer` exercises the echo
server and client against real peers. `scripts/native-socket-live` runs the
loopback cases of the packed C++ test program.

The standalone test binary runs scripted cases by default. Pass `--live` for
loopback peers and real deadlines. The `socket-sanitizers` integration step
runs both groups under AddressSanitizer and ThreadSanitizer separately.
The [macOS job](.github/workflows/socket-macos.yml) runs both groups with
Apple Clang from the checkout. On macOS or Linux with a C++20 compiler that
supports both sanitizers, run the same checks from the repository root.

```sh
scripts/native-socket-live --sanitizers
```

Use `std.testing` in a program's own tests. Its `tick_values`, `tick_times`
and `tick_offsets` read a trace.

`std.math` has `clip`, which keeps a value between two limits, and `exp`, `ln`,
`log` and `normal_cdf`, over natives of its own. `log{base: 10}(value)` takes
its base as a setting.

`std.text` has `split`, `find`, `contains`, `starts_with`, `trim` and
`lower`, over natives of its own. `find` searches `bytes` too. Core supplies
`slice` and `ClosedEnds`.

[`std.file`](spec/file.md) gives the lines of a file, read once or followed,
through a native adaptor. `read_lines` gives every line of a file that does not
change, where it is called.

[`std.csv`](spec/csv.md) divides a line of comma-separated values with
`csv_fields` and writes one with `csv_line`. `to_csv` and `csv_header` write a
struct and its fields' names.

[`std.socket`](spec/socket.md) opens connections with `tcp_connect` and
accepts them with `tcp_listen`. Pass a `TcpStream` to `tcp_received`,
`tcp_pressure` or `tcp_close`. For `tcp_send` and `tcp_pause`, supply the
stream in a `TcpOutput` or `TcpPause`, respectively. Bind `tcp_service` and
`tcp_sockets` for live TCP.

The C++ of `std.math`, `std.text`, `std.file`, `std.csv` and `std.socket`, under
`native/`, is built with every program that has the library in its build,
whether or not the program calls it.

Track [open decisions](https://github.com/hhenson/hgl_std/issues/1) separately
from the specifications.
