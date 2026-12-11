# Modules

Status: STD-32 is agreed, but for its sentences from "Proposed:" on: the
owner's answer D of 2026-12-11, recorded in
[#1](https://github.com/hhenson/hgl_std/issues/1). STD-33 and STD-34 are
proposed. No module is declared yet. The [library shape](library.md) says
what a module is.

## Rules

- **STD-32.** A module or an export is added when a practical example
  needs it: the owner's answer D. Proposed: Its contract page may land
  first, as proposed. Its HGL and its tests land in one change, and nothing
  is exported without all three.
- **STD-33.** Proposed: The first modules are `std.stream`,
  `std.collection` and `std.source`, with the six operations of the first
  table: what the [first example](first-example.md) needs.
- **STD-34.** Proposed: The second table names the subjects later
  operations go under. It reserves those module names. It agrees no
  operation, and for none whether it is core's or the library's (STD-8).

## First operations

| Module | Declaration | Gives | Writes | Written over |
| --- | --- | --- | --- | --- |
| `std.stream` | `fn running_sum<T>(value: atomic<T>) -> atomic<T> requires add_(T, T) -> T` | The sum of the values `value` has published | At each tick of `value` | `state`, `+` |
| `std.stream` | `operator sample<T>(trigger: signal, value: T) -> T` | The value `value` holds, read whole | At each tick of `trigger` at which `value` is read whole. A tick of `value` alone writes nothing | `modified`, `valid`, `all_valid` |
| `std.collection` | `fn keyed<K, V>(key: atomic<K>, value: atomic<V>) -> dict<K, atomic<V>>` | A dictionary that holds, under each key, the last value written under it. It removes no entry | At each tick of `value` while `key` is valid: the entry under the key `key` then holds. A tick of `key` alone writes nothing, and a value that ticks while `key` is not valid is dropped | `delta_value`, a dictionary's delta |
| `std.collection` | `operator sum<C, V>(items: C) -> V` | The sum of a list's members or of a dictionary's values; of none, zero | As a connection, at each tick of its collection the lift is given | `for`, `+` |
| `std.source` | `fn paced<T>(const values: list<delta<T>>, const period: duration) -> T` | Each of `values` in turn, and then nothing | The first one `period` after the start, the rest `period` apart | `yield` |
| `std.source` | `fn every(const period: duration) -> datetime` | Its evaluation time | Each `period`, the first one `period` after the start | `yield`, `clock` |

A write is a `return` of that value in its cycle, and in a source a
`yield` of it (SOURCE-1). Whether a write is a tick is the language's and
core's (TIME-7, END-5), and the library adds nothing to it. A set given the
members it holds, an empty list or dictionary given to a valid empty one,
and a delta that names no change where the result is valid are no tick:
`sample` of an unchanged set is silent, and so is an entry of `paced` that
changes nothing.

A whole read is admitted where its value is `valid`, and that of a struct,
a tuple or a fixed list where it is `all_valid` (TIME-1). Admitted, it is
read as the language reads it, and the library adds no guard: a
`list<V>` with a position that holds no value reads NaN there for an
`f64`, and for an element type with no such value the read fails the node
(`value.unset_read`, TIME-1). `sample` of a `list<i64>` with a gap so
fails at its trigger, and writes nothing.

Rule families (STD-16): `STDSTREAM` for `std.stream`, `STDCOLLECTION` for
`std.collection`, `STDSOURCE` for `std.source`.

`running_sum`, `keyed`, `paced` and `every` are functions: one body serves
every type (STD-17). `running_sum` and `keyed` take what is held whole, an
`atomic<T>`, which a scalar is; a collection, a tuple or a struct is given
as an `atomic`. A tick of one publishes its whole value, a published null
of an `atomic<W?>` among them (TYPE-16), so `keyed` writes under its key
the value `value` holds, whatever `key` did since the tick before. Its key
is whole too: no key is read part published.

`sample` is an operator: its candidates differ by what a whole read needs.
One takes a struct and one a fixed list, each read where it is
`all_valid`; one takes every other type, read where it is `valid`. A tuple
has none yet, and a call that gives one rejects. A window is not sampled:
its result takes arrivals alone (TYPE-11).

`sum` is an operator: its candidates differ by collection, and a program
adds one for a type of its own. Its first candidates are value candidates,
for a `list<V>`, a `list<V, N>` and a `dict<K, V>`, with V an `i64` or an
`f64`. A set has none yet, and no set holds an `f64` (TYPE-1). Every member
is added from zero: a list's in its order, and a dictionary's values in
the order it gives, which the language does not fix (CTRL-12), so the last
digits of an `f64` sum of one may differ between implementations.

On a connection `sum` is the lift of those candidates and nothing else
(STD-19, FN-6). It is evaluated at each tick of its collection, and writes
the sum, an equal one included.

| Collection | The lift is given it | What is added |
| --- | --- | --- |
| `list<V>` | Where it is `valid` (FN-12) | Every position. One that holds no value is NaN for an `f64`, and so is the sum; for an `i64` the read fails the node (`value.unset_read`, TIME-1) |
| `list<V, N>` | Where it is `all_valid` (FN-12) | Every position |
| `dict<K, V>` | Where it is `valid` (FN-12) | The value of each entry that has one (TIME-1) |

A growing `list<i64>` that holds 1 and 3 with a gap between them so fails,
and gives no 4. A caller that wants the members that are valid added as
each changes writes core's `reduce(add_, items, 0)`, which is another
operation (RED-2).

`paced` and `every` require a period above zero:
`expect period > 0s raises "std.source.period"` (FN-20, STD-21). Their
timing rests on SOURCE-2 and SOURCE-3, whose timing sentences are proposed
in the language.

## Later subjects

| Module | Subject | What a later example may bring | Waits on |
| --- | --- | --- | --- |
| `std.stream` | One stream's ticks | A count of ticks, dropping repeats, a lag, a delay, a gate, a merge, a fallback, running statistics | Nothing |
| `std.collection` | Building and summarising collections | A mean, the least and the greatest, an order, a position of a member | Core's `len`, `in` and `remove` for some |
| `std.source` | Streams from constants and the run's time | One value at the start, a value at a time | Nothing |
| `std.math` | Numbers | Mathematics beyond core's basic operations | The owner's agreement, case by case, of what is core's and what is the library's with a native (STD-8) |
| `std.text` | Text | Splitting, searching, case, trimming | Natives throughout: the same agreement (STD-8) |
| `std.calendar` | Dates and times | The parts of a date and of a time | Natives: the same agreement (STD-8) |
| `std.testing` | A program's tests | Value functions over a trace: its values, its times, closeness | Nothing |

A window needs no module: a `rolling_window` given to a value function is
the list it holds (FN-12), so `std.collection` serves it.

## Core boundary

Each operation of the first table is HGL over the core exports its last
column names.
