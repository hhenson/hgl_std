# std.source

Status: proposed, STDSOURCE-1 to STDSOURCE-12, but for STDSOURCE-5, which is
agreed (owner, 2026-12-18,
[hgl_std#1](https://hg-linux192.tail30a992.ts.net/forge/hhenson/hgl_std/issues/1)).
`paced` and `every` are declared in [std.source](../hgl/std/source.hgl), with
their tests in [tests/source.hgl](../tests/source.hgl) (STD-32, STD-36).
`timed` is declared and tested in the same files (STDSOURCE-8, STDSOURCE-10
to STDSOURCE-12). The
other rules stay proposed until the owner agrees them. Its timing
rests on SOURCE-2 and SOURCE-3 of the language, whose sentences are proposed
but for those that begin "Agreed:". The [modules](modules.md) page lists the
module among the library's.

## Scope

`std.source` holds streams made from constants and from the run's time. A
source has no temporal parameter: what it publishes comes from its
configuration and the clock (SOURCE-1).

| Category | Covers | Example functions |
| --- | --- | --- |
| Constants over time | Streams that publish values fixed when the graph is built, each at a time the source sets | `paced`, `timed`; one value at the start |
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
The module exports no value function. Its two private ones, `times_rise` and
`not_passed`, check the times of `timed`. A value function over a time or a
constant belongs where its subject does, and a program lifts it onto a
source: a `const fn` of a `datetime` given `every(period: 1h)` is evaluated
at each of its ticks (FN-6).

## Operations

| Declaration | Gives | Writes |
| --- | --- | --- |
| `fn paced<T>(const values: list<delta<T>>, const period: duration) -> T` | Each of `values` in turn, and then nothing | The first one `period` after the start, the rest `period` apart |
| `fn every(const period: duration) -> datetime` | Its evaluation time | Each `period`, the first one `period` after the start |
| `fn timed<T>(const values: list<tuple<datetime, delta<T>>>) -> T` | The value of each of `values`, and then nothing | Each at its own time |

Each is a function: one body serves every type (STD-17). The start is the
source's first evaluation (SOURCE-2). A write is a `yield` of the value
(SOURCE-1). Whether a write is a tick is the language's and core's (TIME-7,
END-5), and the library adds nothing to it.

## Rules

- **STDSOURCE-1.** Proposed: What each export of `std.source` publishes comes
  from one source (SOURCE-1): a `fn` with a `yield`, no temporal parameter,
  and a declared result, which writes only with `yield`. `paced` and `every`
  are themselves that source. `timed` is a graph that checks its times as it
  is built (FN-20) and gives the result of a private source, `played`.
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

### Values at their own times

The owner agreed on 2027-01-01 that values read before the run can be played
at their own times, as one source beside others
([hgl_std#216](https://hg-linux192.tail30a992.ts.net/forge/hhenson/hgl_std/issues/216)).
The rules are proposed.

- **STDSOURCE-10.** Proposed: `timed<T>(values)` writes the value of each
  entry at the entry's time, in order. An entry's value is a `delta<T>`, as
  an entry of `paced` is: STDSOURCE-3 says where it ticks, and there is no
  `timed<T>` for a T with no delta. An entry at the start is written in the
  first cycle. After the last one `timed` finishes as `paced` does
  (STDSOURCE-4). `values` has the type of a trace (TST-16, CRUN-8), so what an
  `eval` returned plays again. A test gives the trace to a `const fn` first,
  whose result is the list: a trace itself is no `const` argument of an eval
  (TST-3). A trace holds published changes alone: a loss
  of validity is not in it.
- **STDSOURCE-11.** Proposed: The times of `values` strictly rise:
  `expect times_rise<T>(values) raises "std.source.time_order"`. Equal or
  falling times fail as the graph is built, before anything starts, also
  where the run would end before them.
- **STDSOURCE-12.** Proposed: A value before the source's first evaluation
  fails with `std.source.before_start`, and nothing is written. The
  language alone would skip it in silence (SOURCE-3). The first evaluation
  is the run's start, unless the source is in a part that starts later: a
  branch selected then, or a captured part that starts again (ERR-8). There
  an earlier value fails too. To start part way through a history, give the
  entries from that time on. Where T publishes whole, as a scalar does, that is
  enough. Where an entry is a change, as of a set, a dictionary, a list or a
  struct, the first entry kept has to be the whole value at its time, written as
  a change from nothing: the change alone loses what was held before. Of
  `{1, 2}` and then 3 added, a start at the second entry gives `{1, 2, 3}`.

A value at or after the run's end is not written, and is no failure
(STDSOURCE-8).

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

test timed_writes_each_value_at_its_time {  # STDSOURCE-8, STDSOURCE-10
    let opening = @2026-01-05T09:30:00Z
    assert eval{start: opening, length: 5s} timed<i64>(
        values: [(opening, 10), (opening + 3s, 20), (opening + 5s, 30)],
    ) == [0s: 10, 3s: 20]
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

## Back-test and live run

A graph reads a feed. The application binds what serves it: `timed` over a
history in a back-test, the real adaptor in a live run (SVC-11, SVC-27,
STD-55). The graph does not know which it is. The program is in
[tests/replay.hgl](../tests/replay.hgl), with the applications
[replay_backtest](../tests/replay_backtest.hgl) and
[replay_live](../tests/replay_live.hgl).

```hgl
export feed quotes() -> result<Quote, error>

export fn exposure(const quantity: f64 = 100.0) -> result<f64, error> => worth(quotes(), quantity)

export adaptor quotes_replay{history: list<tuple<datetime, Quote>>} serves quotes {
    quotes = known(timed<atomic<Quote>>(history))
}

export adaptor quotes_live serves quotes {
    quotes = quote_of(file_lines())
}
```

```hgl
application std_tests.replay_backtest

use std_tests.replay::{exposure, january_5, quotes_replay}

inject run_config{start: @2026-01-05T08:00:00Z, length: 9h}
bind quotes_replay{history: january_5()}

eval exposure()
```

```hgl
application std_tests.replay_live

use std.file::{file_reader, file_service}
use std_tests.replay::{exposure, quotes_live}

inject run_config{length: 5s}
bind quotes_live
bind file_service
bind file_reader{file_name: "tests/data/quotes.csv"}

run exposure()
```

The feed gives a quote or an `err`, and `exposure` gives a failure on (STD-47,
STD-58). `known` makes an `ok` of each quote of the history. `quote_of` makes an
`err` of a line that is not `BID,ASK`, and the quotes after it still arrive. A
failure to read the file is an `err` too, and the last thing the feed gives
(STDFILE-8). The end of the file gives nothing.

`january_5` is a value function that gives the history. It is HGL source, so
this back-test plays no file. Playing one, from the lines that `read_lines`
gives before the run (STDFILE-16), is left to
[hgl_std#220](https://hg-linux192.tail30a992.ts.net/forge/hhenson/hgl_std/issues/220).

Not replayed this way:

- A `request` (SVC-29). A back-test binds a stand-in for the other side.
- A history too large to hold as a list, and recording and replay by the
  runner. They are not part of this module.

### The same in hgraph

As its source stood on 2027-01-01
([c819d1ac](https://github.com/hhenson/hgraph/tree/c819d1ac5b410c1ec1bed8f7ab195f2263cce63c)):

| | `timed` | A Python `@generator`, hgraph's pull source | `replay` of a recording in memory |
| --- | --- | --- | --- |
| Values come from | A list given to the call | What the generator yields | What `record` left in `GlobalState`, by `recordable_id` and key |
| A time not after the one before | Fails as the graph is built | Fails when the generator reaches it | Not checked: entries of one time are applied in one cycle |
| A value before the start | Fails | Skipped in silence | Skipped in silence |

hgraph's `record` and `replay` choose a backend, in memory or a data frame, by
the run's configuration, and its components can record, replay, compare and
recover by a mode set outside the graph. `timed` has no mode: the application
binds another adaptor.

## Core boundary

The module is HGL over the language's `yield`, core's `clock` and the
run's start and end. It declares no native (STD-2): no heading `Natives`
(STD-23).
