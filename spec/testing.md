# std.testing

Status: STDTESTING-1 to STDTESTING-7. Rules marked **agreed** record the
owner's answers of 2026-12-22
([hgl_std#1, comment 110248](https://hg-linux192.tail30a992.ts.net/forge/hhenson/hgl_std/issues/1#issuecomment-110248));
the rest are **proposed**. `tick_values`, `tick_times` and `tick_offsets` are
declared in [std.testing](../hgl/std/testing.hgl), and their tests are in
[tests/testing.hgl](../tests/testing.hgl).

`std.testing` is the contract page of the module (STD-16). The
[library shape](library.md) says what a module is.

## What the module covers

A program's tests: value functions over a trace. A trace is the output of an
`eval` or a `run`, a `list<tuple<datetime, delta<T>>>` for a result type T
(TST-16, CRUN-8).

| Declaration | Gives, for each tick |
| --- | --- |
| `const fn tick_values<T>(trace: list<tuple<datetime, T>>) -> list<T>` | What it published |
| `const fn tick_times<T>(trace: list<tuple<datetime, T>>) -> list<datetime>` | The instant it came at |
| `const fn tick_offsets<T>{origin: datetime = earliest_start}(trace: list<tuple<datetime, T>>) -> list<duration>` | How long after the run's start it came |

Where the values are known exactly, compare the trace itself:
`assert eval f(...) == [7, _, 9]`. A mismatch there names the time and both
values (TST-4). These functions are for a test about one side of a trace, or
one that computes from it.

## Rules

- **STDTESTING-1.** Agreed. The module exports `tick_values`, `tick_times`
  and `tick_offsets`. It has no function for whether two values are close:
  that is for core's `==` and its tolerances.
- **STDTESTING-2.** Proposed. Each export is a `const fn` with one body for
  every T (STD-17). It takes any `list<tuple<datetime, T>>`, a trace or a
  written list. A list of values alone is no trace, and rejects
  (`type.mismatch`). None declares a failure code or a native.
- **STDTESTING-3.** Proposed. Each gives one member for each tick, a tick equal
  to the one before and a published null included. A cycle that published
  nothing, `_` in a dense trace, gives none. An empty trace gives `[]`. The
  members are in the order of the list given. A run's trace is in time order
  (CRUN-8), and so are they; a written list is neither sorted nor checked.
- **STDTESTING-4.** Proposed. `tick_values` gives what the trace holds: each
  tick's delta (TST-16). That is the value for a scalar, and the change alone
  for a struct, a list, a set or a dictionary.
- **STDTESTING-5.** Agreed. `tick_times` gives instants: each tick's
  evaluation time.
- **STDTESTING-6.** Proposed. `tick_offsets` gives each tick's evaluation
  time less `origin`. A trace does not hold its run's start, so the call
  gives it. Left out, it is `earliest_start`, the start of an `eval` given
  none (CRUN-2). `origin` sets how the offsets are measured, so it is a
  configuration parameter, in braces (FN-18), as the owner has it for a
  setting ([hgl_std#1, comment 110549](https://hg-linux192.tail30a992.ts.net/forge/hhenson/hgl_std/issues/1#issuecomment-110549)).
- **STDTESTING-7.** Proposed. `origin` is used as given and is not checked
  against the trace. A run given a `start` needs the same instant here. A
  real-time `run` given none starts at the host clock's time (CRUN-2), so a
  test that wants its offsets gives the run a `start`. A tick before
  `origin` gives a negative duration.

## Examples

Here `doubled` is `fn doubled(value: i64) -> i64 => value * 2`.

```hgl
assert tick_values(eval doubled(value: [7, _, 7, 9])) == [14, 14, 18]

assert tick_times(eval{start: @2026-01-05T09:00:00Z} doubled(value: [0s: 7, 2s: 9]))
    == [@2026-01-05T09:00:00Z, @2026-01-05T09:00:02Z]

assert tick_offsets(eval doubled(value: [0s: 7, 2s: 9])) == [0s, 2s]
```

A run given a `start` passes it to both:

```hgl
let opened = @2026-01-05T09:00:00Z
let trace = eval{start: opened} doubled(value: [1s: 7, 3s: 9])
assert tick_offsets{origin: opened}(trace) == [1s, 3s]
```

A struct's tick is its change. `copied_quote` publishes each change of its
`Quote`:

```hgl
assert tick_values(eval copied_quote(value: [Quote(bid: 1.0, ask: 2.0), delta<Quote>(ask: 3.0)]))
    == [delta<Quote>(bid: 1.0, ask: 2.0), delta<Quote>(ask: 3.0)]
```

## Core boundary

`std.testing` is HGL over `append`, the subtraction of two instants and
`earliest_start`, and needs no native (STD-2).
