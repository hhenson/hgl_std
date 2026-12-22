# std.math

Status: proposed, STDMATH-1 to STDMATH-7. The name `clamp` was compared with
the best-known libraries, as the owner asked
([hgl_std#1, comment 110248](https://hg-linux192.tail30a992.ts.net/forge/hhenson/hgl_std/issues/1#issuecomment-110248)):
Rust, C++ and Java say `clamp`, NumPy and pandas `clip`. `clamp` is declared in
[std.math](../hgl/std/math.hgl), and its tests are in
[tests/math.hgl](../tests/math.hgl).

`std.math` is the contract page of the module (STD-16). The
[library shape](library.md) says what a module is.

## What the module covers

Mathematics beyond core's basic operations (STD-33).

| Declaration | Gives |
| --- | --- |
| `const fn clamp<T>(value: T, low: T, high: T) -> T` | `value`, kept between two limits |

## Rules

- **STDMATH-1.** Proposed. An operation belongs to `std.math` when it is
  mathematics on values and core does not hold it. It is a value function
  where possible (STD-37).

### clamp

```hgl
const fn clamp<T>(value: T, low: T, high: T) -> T
    requires T in {i64, f64}
    expect low <= high raises "std.math.clamp_range"
```

- **STDMATH-2.** Proposed. `clamp` gives `low` where `value` is below it,
  `high` where `value` is above it, and otherwise `value`. The limits are
  included, and may be equal.
- **STDMATH-3.** Proposed. The three arguments have one type, `i64` or `f64`.
  A call that mixes them, or gives another type, rejects.
- **STDMATH-4.** Proposed. `low` above `high`, or a limit that is NaN, fails
  with `std.math.clamp_range`, when FN-20 says. `clamp` does not exchange
  crossed limits (STD-21).
- **STDMATH-5.** Proposed. A NaN `value` gives NaN.
- **STDMATH-6.** Proposed. On a connection `clamp` is its lift and nothing
  else (STD-19, FN-6): once every input is valid, it writes at each tick of
  one, an equal result included. A limit may be a connection too. A limit
  that ticks is a tick of the result, and one that crosses the other fails
  the node.
- **STDMATH-7.** Proposed. `clamp` is one function: one body serves both
  types (STD-17).

A sensor reading kept in its range:

```hgl
use std.math::{clamp}

fn in_range(reading: f64, high: f64) -> f64 => clamp(reading, 0.0, high)

assert clamp(12.0, 0.0, 10.0) == 10.0
assert eval in_range(reading: [12.0, _, 3.0], high: [10.0, 11.0, _]) == [10.0, 11.0, 3.0]
```

In the second cycle the limit alone ticks: the reading held is 12.0, and the
result is the new limit.

## Core boundary

`std.math` is HGL over core's `<`, `>` and `<=`, and needs no native (STD-2).
