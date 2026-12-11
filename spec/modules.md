# Modules

Status: proposed, STD-32 to STD-34. No module is declared yet. The
[library shape](library.md) says what a module is.

## Rules

- **STD-32.** Proposed: A module or an export is added when a practical
  example needs it. Its contract page may land first, as proposed. Its HGL
  and its tests land in one change, and nothing is exported without all
  three.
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
| `std.collection` | `operator sum<C, V>(items: C) -> V` | The sum of a list's members or of a dictionary's values; of none, zero | As the paragraphs below have it | `reduce`, `add_` |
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
adds one for a type of its own. Its first candidates take a `list<V>`, a
`list<V, N>` with N above zero, and a `dict<K, V>`, for V an `i64` or an
`f64`. A `list<V, 0>` has none, value or temporal: core's tree `reduce`
takes no list of no positions (RED-3). A set has none yet, and no set holds
an `f64` (TYPE-1).

- Of ordinary values it is a value candidate: every member is added, a
  list's in its order.
- Of a connection it is a temporal candidate, which a call selects before
  a lift (GEN-5): core's tree `reduce` of `add_`, given zero. It ticks as
  that `reduce` does, and with no valid member it is zero (RED-2).
- The two differ in what follows, which the contract of `sum` states
  (STD-19).

| Collection | The temporal candidate adds | Where the value candidate differs |
| --- | --- | --- |
| `list<V>` | The positions that are valid, in the grouping the implementation chooses (RED-2, RED-3) | Given the list whole, it reads a position that holds no value as NaN for an `f64` and fails for an `i64` (TIME-1). It adds in list order, so the last digits of an `f64` sum may differ (RED-7) |
| `list<V, N>`, N above zero | The positions that are valid, in position order from the first that is (RED-2, RED-3) | It is given the list only where it is `all_valid` (FN-12) |
| `dict<K, V>` | The values that are valid, in the grouping the implementation chooses (RED-2, RED-4) | It adds in the order the dictionary gives, which the language does not fix (CTRL-12) |

Where the implementation chooses the grouping, the last digits of an `f64`
sum may differ between implementations. A caller that needs one grouping
of a list writes core's ordered `reduce`.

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
column names. `sum` of a collection that changes needs an implementation
that runs core's `reduce` over one (RED-1 to RED-7).
