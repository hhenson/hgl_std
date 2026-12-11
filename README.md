# HGL standard library

Optional HGL library contracts, implementations, and tests, built on the
mandatory [core](https://github.com/hhenson/hgl_core) and
[language specification](https://github.com/hhenson/hgl_spec).

Read the [foundation charter](spec/foundation.md). The
[library shape](spec/library.md), the [modules](spec/modules.md) and the
[first example](spec/first-example.md) are agreed (owner, 2026-12-11).

The library's HGL is in `hgl/` (STD-16): `std.stream` (`running_sum`,
`sample`), `std.collection` (`keyed`, `sum`) and `std.source` (`paced`,
`every`). Its tests are in `tests/`
(STD-29). Run them with the library's own roots:

```text
hgl test hgl tests --target hgraph
```

Track [open decisions](https://github.com/hhenson/hgl_std/issues/1) separately
from the specifications.
