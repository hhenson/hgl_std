# HGL standard library

Optional HGL library contracts, implementations, and tests, built on the
mandatory [core](https://github.com/hhenson/hgl_core) and
[language specification](https://github.com/hhenson/hgl_spec).

Start with [runnable stream examples](spec/runnable-examples.md) for
`std.stream.cumulative_sum` and `std.stream.sample`.

Read the [foundation charter](spec/foundation.md). The
[library shape](spec/library.md), the [modules](spec/modules.md) and the
[first example](spec/first-example.md) are agreed (owner, 2026-12-11).

The library's HGL is in `hgl/` (STD-16): `std.stream` (`cumulative_sum`,
`sample`), `std.collection` (`group_by`, `sum`) and `std.source` (`paced`,
`every`). Its tests are in `tests/`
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

The tests of `std.socket` that need another side are in
`tests/data/socket_peer_live.hgl.in`. The release step `tests-live` runs them
with all the others, through `scripts/socket-live`, which plays that side.

`std.testing` is for a program's own tests: `tick_values`, `tick_times` and
`tick_offsets` read a trace.

A project names the library in its `hgl.toml` as `std = "RELEASE"`; until the
first release, as `std = { git = "https://github.com/hhenson/hgl_std", rev = "COMMIT" }`.
`compiler` in this repository's [`hgl.toml`](hgl.toml) is the compiler release the library was
built on, and its minimum (STD-24, FND-12).

`std.math` has `clip`, which keeps a value between two limits, and `exp`, `ln`
and `normal_cdf`, over natives of its own.

`std.text` has `split`, `slice`, `find`, `contains`, `starts_with`, `trim` and
`lower`, over natives of its own. `find` searches `bytes` too.

[`std.file`](spec/file.md) gives the lines of a file, read once or followed,
through a native adaptor.

[`std.socket`](spec/socket.md) has a TCP client that receives and sends bytes:
the services `tcp_received`, `tcp_send` and `tcp_shutdown`, over a channel and
a native adaptor.

The C++ of `std.math`, `std.text`, `std.file` and `std.socket`, under
`native/`, is built with every program that has the library in its build,
whether or not the program calls it.

Track [open decisions](https://github.com/hhenson/hgl_std/issues/1) separately
from the specifications.
