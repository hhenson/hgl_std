# Modules

Status: proposed, STD-32 to STD-34. No module is declared yet. The
[library shape](library.md) says what a module is.

## Rules

- **STD-32.** Proposed: A module or an export is added when a practical
  example needs it, in one change with its contract page, its HGL and its
  tests. Nothing is exported ahead of them.
- **STD-33.** Proposed: The first modules are `std.stream`,
  `std.collection` and `std.source`, with the six operations of the first
  table: what the [first example](first-example.md) needs.
- **STD-34.** Proposed: The second table names the subjects later
  operations go under. It reserves those module names and agrees no
  operation.

## First operations

| Module | Declaration | Gives | Ticks | Written over |
| --- | --- | --- | --- | --- |
| `std.stream` | `fn running_sum<T>(value: T) -> T requires add_(T, T) -> T` | The sum of the values `value` has published | At each tick of `value` | `state`, `+` |
| `std.stream` | `fn sample<T>(trigger: signal, value: T) -> T` | The value `value` holds | At each tick of `trigger`, once `value` is valid | `modified`, `valid` |
| `std.collection` | `fn keyed<K, V>(key: K, value: V) -> dict<K, V>` | A dictionary that holds, under each key `key` has held, the last value published with it | At each tick of `value`, as a change to that one entry | `delta_value`, a dictionary's delta |
| `std.collection` | `operator sum<C, V>(items: C) -> V` | The sum of a list's or a set's members, or of a dictionary's values; of none, zero. First for `i64` and `f64` | As a connection, when its collection changes | `reduce`, `add_` |
| `std.source` | `fn paced<T>(const values: list<delta<T>>, const period: duration = 1s) -> T` | Each of `values` in turn, and then nothing | The first one `period` after the start, the rest `period` apart | `yield` |
| `std.source` | `fn every(const period: duration) -> datetime` | Its evaluation time | Each `period`, the first one `period` after the start | `yield`, `clock` |

Rule families (STD-16): `STREAM` for `std.stream`, `COLLECT` for
`std.collection`, `SRC` for `std.source`.

`running_sum`, `sample`, `keyed`, `paced` and `every` are functions: one
body serves every type. `sum` is an operator: its candidates differ by
collection, and a program adds one for a type of its own (STD-17). `sum` of
ordinary values is a value candidate; of a connection, a temporal candidate
over core's `reduce`, which holds what the value candidate gives (STD-19).

## Later subjects

| Module | Subject | What a later example may bring | Waits on |
| --- | --- | --- | --- |
| `std.stream` | One stream's ticks | A count of ticks, dropping repeats, a lag, a delay, a gate, a merge, a fallback, running statistics | Nothing |
| `std.collection` | Building and summarising collections | A mean, the least and the greatest, an order, a position of a member | Core's `len`, `in` and `remove` for some |
| `std.source` | Streams from constants and the run's time | One value at the start, a value at a time | Nothing |
| `std.math` | Numbers | A sign, a clamp, the smaller and the larger of two | A root, a power, an exponential and a logarithm need natives (STD-8) |
| `std.text` | Text | Splitting, searching, case, trimming | Natives throughout (STD-8): no module before core declares them |
| `std.time` | Dates and times | The parts of a date and of a time | Natives (STD-8) |
| `std.testing` | A program's tests | Value functions over a trace: its values, its times, closeness | Nothing |

A window needs no module: a `rolling_window` given to a value function is
the list it holds (FN-12), so `std.collection` serves it.

## Core boundary

Each operation of the first table is HGL over the core exports its last
column names. `sum` of a collection that changes needs an implementation
that runs core's `reduce` over one (RED-1 to RED-7).
