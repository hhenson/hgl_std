# std.source

Status: proposed, STDSOURCE-1 to STDSOURCE-9, but for STDSOURCE-5, which is
agreed (owner, 2026-12-18,
[hgl_std#1](https://hg-linux192.tail30a992.ts.net/forge/hhenson/hgl_std/issues/1)).
`paced` and `every` are declared in [std.source](../hgl/std/source.hgl), with
their tests in [tests/source.hgl](../tests/source.hgl) (STD-32, STD-36). The
other eight rules stay proposed until the owner agrees them. Its timing
rests on SOURCE-2 and SOURCE-3 of the language, whose sentences are proposed
but for those that begin "Agreed:". The [modules](modules.md) page lists the
module among the library's.

## Scope

`std.source` holds streams made from constants and from the run's time. A
source has no temporal parameter: what it publishes comes from its
configuration and the clock (SOURCE-1).

| Category | Covers | Example functions |
| --- | --- | --- |
| Constants over time | Streams that publish values fixed when the graph is built, each at a time the source sets | `paced`; one value at the start; a value at a given time |
| The run's time | Streams that publish the time itself | `every` |

Not in the module:

- What takes a stream: its ticks, its history, a gate or a merge. That is
  `std.stream`.
- What computes from a source's values: the hour of an `every`, the sum of
  a `paced` feed. That is core's property or a value function in the module
  of its subject, lifted onto the source (FN-6). `sum` is in
  `std.collection`. Proposed: the hour is core's property. It depends on
  core's IDX-8
  ([hgl_core#719](https://hg-linux192.tail30a992.ts.net/forge/hhenson/hgl_core/issues/719)),
  which is open and builds on the language's TYPE-2 properties
  ([hgl_spec#541](https://hg-linux192.tail30a992.ts.net/forge/hhenson/hgl_spec/issues/541)).

## Value functions first

An operation that controls no activation, keeps no state and needs no
`start` or `stop` is provided as a `const fn` that can be lifted, where
that is possible (STD-37).

A source does not meet that: it sets its own next evaluation with each
`yield`, and keeps its place from one `yield` to the next (SOURCE-1). It is
a graph-style temporal function, and the preference does not apply to it.
The module declares no value function. A value function over a time or a
constant belongs where its subject does, and a program lifts it onto a
source: a `const fn` of a `datetime` given `every(period: 1h)` is evaluated
at each of its ticks (FN-6).

## Operations

| Declaration | Gives | Writes |
| --- | --- | --- |
| `fn paced<T>(const values: list<delta<T>>, const period: duration) -> T` | Each of `values` in turn, and then nothing | The first one `period` after the start, the rest `period` apart |
| `fn every(const period: duration) -> datetime` | Its evaluation time | Each `period`, the first one `period` after the start |

Both are functions: one body serves every type (STD-17). The start is the
source's first evaluation (SOURCE-2). A write is a `yield` of the value
(SOURCE-1). Whether a write is a tick is the language's and core's (TIME-7,
END-5), and the library adds nothing to it.

## Rules

- **STDSOURCE-1.** Proposed: Each export of `std.source` is a source
  (SOURCE-1): a `fn` with a `yield`, no temporal parameter, and a declared
  result. It writes only with `yield`.
- **STDSOURCE-2.** Proposed: `paced<T>(values, period)` writes the entries
  of `values` in their order, the first `period` after the start and each
  later one `period` after the one before. An entry is a `delta<T>`
  (TYPE-16), published as that change (TIME-7). Where T publishes whole, as
  a scalar does, `delta<T>` is T and each entry is the value.
- **STDSOURCE-3.** Proposed: An entry of `paced` ticks where the language
  and core say a publication does (TIME-7, END-5). A delta that names no
  change where the result is valid is no tick: a set given the members it
  holds, an empty list or dictionary given to a valid empty one. Where the
  result of a set, a growing list (`list<V>`) or a dictionary was never
  published or was wholly invalidated, an empty delta makes it a valid
  empty value. A fixed list (`list<V, N>`, N above zero) is valid where a
  position is, and an empty delta sets none: it leaves the list as it is
  and is no tick; a `list<V, 0>` is as an empty collection is (TIME-7).
  A growing list whose last valid position lost its value keeps its size: an
  empty delta leaves it invalid and is no tick, until an entry gives a
  position a value or truncates it with `size_modified: 0`, which
  publishes a valid empty list (TIME-7).
- **STDSOURCE-4.** Proposed: After its last entry `paced` finishes
  (SOURCE-4). Finishing itself writes nothing and invalidates nothing: the
  result holds what the entries left (TIME-7). What the type does with time
  goes on: a value still leaves a `rolling_window` of a duration once its age
  passes the maximum, and the window ticks for that exit (TYPE-11, END-9).
  An empty `values` never ticks and leaves the result not valid.
- **STDSOURCE-5.** Agreed (owner, 2026-12-18). There is no `paced<T>` for a T
  that is a `signal` or that has no delta: the call rejects as the language
  has it. A T that is a `signal` is rejected as a result (`signal.position`,
  TYPE-12). A T that is no signal and has no delta, as a `Type` (TYPE-19,
  proposed in the language), rejects with `delta.unsupported_shape`
  (TYPE-16a). Proposed, in place of the answer's "before its delta is looked
  at": a `signal` has no delta either, so its call rejects with
  `delta.unsupported_shape` as well (GEN-1a, TYPE-16a).
- **STDSOURCE-6.** Proposed: `every(period)` writes the time of the cycle it
  ticks in, the first `period` after the start and each later one `period`
  after the one before. Its ticks are distinct: each time is after the last.
  It never finishes, and runs to the run's end. The value is the time of the
  tick, not that of the evaluation which scheduled it.
- **STDSOURCE-7.** Proposed: `paced` and `every` require a period above
  zero: `expect period > 0s raises "std.source.period"` (FN-20, STD-21). A
  zero or a negative period fails with that code, whatever it would fail
  with in the language (SOURCE-2, SOURCE-3). `std.source.period` is in the
  module's one `errors` block (ERR-16).
- **STDSOURCE-8.** Proposed: A run's end is exclusive. A source writes
  nothing at or after it, and an entry of `paced` the run ends before is
  not written. The library adds no tolerance, rounding, clamp or fallback
  to a time (STD-21): a target the language cannot form fails as
  SOURCE-2 says.

### Alignment

- **STDSOURCE-9.** Proposed extension of STD-34 and STDSOURCE-6.
  `fn every{const origin: datetime? = null}(const period: duration) -> datetime`.
  Omitted or null keeps the current first tick. With an origin, take
  the first `origin + k × period` strictly after start, for integer k
  of either sign, then advance by period. Hold one next time. No input
  ticks can collide and no NaN or error is admitted. STDSOURCE-7 and
  STDSOURCE-8 still apply. Compare a periodic timer with a phase.

```hgl
fn aligned() -> datetime => every{origin: @2026-01-05T09:30:00Z}(period: 1m)
```

Test start at 09:30:20 UTC (first tick 09:31), on the grid, before the
origin by several periods, omitted and null origin, invalid period,
time overflow and a run ending exactly at the first tick.

## Examples

Proposed illustrations. They are not executed; no conformance is claimed.
A trace written `[1s: x]` is a timed one (TST-5) and gives times from the
run's start.

```hgl
test paced_writes_each_entry_in_turn {  # STDSOURCE-2, STDSOURCE-4
    assert eval{length: 5s} paced<i64>(values: [10, 20, 30], period: 1s) ==
        [1s: 10, 2s: 20, 3s: 30]
}

test paced_ends_with_the_run {  # STDSOURCE-8
    assert eval{length: 3s} paced<i64>(values: [10, 20, 30], period: 1s) ==
        [1s: 10, 2s: 20]
}

test paced_writes_changes {  # STDSOURCE-2, STDSOURCE-3
    assert eval{length: 5s} paced<set<i64>>(
        values: [
            delta<set<i64>>(added: {1, 2}),
            delta<set<i64>>(added: {1, 2}),
            delta<set<i64>>(added: {3,}),
        ],
        period: 1s,
    ) == [1s: {1, 2}, 3s: {1, 2, 3}]
}

test every_writes_its_time {  # STDSOURCE-6
    let opening = @2026-01-05T09:30:00Z
    assert eval{start: opening, length: 4s} every(period: 1s) ==
        [1s: opening + 1s, 2s: opening + 2s, 3s: opening + 3s]
}

fn every_with(const period: duration) -> datetime => every(period: period)

fn paced_with(const period: duration) -> i64 => paced<i64>(values: [1], period: period)

test a_period_is_above_zero {  # STDSOURCE-7
    assert raises("std.source.period") { eval{length: 3s} every_with(period: 0s) }
    assert raises("std.source.period") { eval{length: 3s} paced_with(period: -1s) }
}
```

Deliberate rejection: `paced<signal>(values: [], period: 1s)` rejects with
`signal.position` and `delta.unsupported_shape` (STDSOURCE-5).

In `paced_writes_changes` the second entry changes nothing, so the set ticks
at the first and the third entry alone.

In `a_period_is_above_zero` each period reaches its source through a graph's
`const` parameter, so the guard is checked as the program runs (FN-20). A
failure where the call is compiled cannot satisfy `assert raises` (TST-11).

## Core boundary

The module is HGL over the language's `yield`, core's `clock` and the
run's start and end. It declares no native (STD-2): no heading `Natives`
(STD-23).
