# Modules

Status: agreed, STD-32 to STD-34 (owner, 2026-12-11). Changed by the
owner's answers of 2026-12-22, in the module table that STD-33 names: the
rows of `std.file`, `std.socket`, `std.text`, `std.math` and `std.testing`
([hgl_std#1, comment 110248](https://hg-linux192.tail30a992.ts.net/forge/hhenson/hgl_std/issues/1#issuecomment-110248)),
and the removal of `std.calendar`, whose work is core's
([hgl_core#719](https://hg-linux192.tail30a992.ts.net/forge/hhenson/hgl_core/issues/719)).
The row of `std.socket` says bytes by the owner's word of 2026-12-24
([hgl_std#87](https://hg-linux192.tail30a992.ts.net/forge/hhenson/hgl_std/issues/87)),
and connections of both sides by the design agreed the same day
([hgl_std#88](https://hg-linux192.tail30a992.ts.net/forge/hhenson/hgl_std/issues/88)).
The rows of `std.csv` and `std.json`, and `read_lines` in `std.file`, are the
owner's of 2027-01-01
([hgl_std#215](https://hg-linux192.tail30a992.ts.net/forge/hhenson/hgl_std/issues/215)).
The [library shape](library.md) says what a module is.

## Rules

- **STD-32.** A module or an export is added when a practical
  example needs it. Its contract page may land first, as proposed. Its HGL
  and its tests land in one change, and nothing is exported without all
  three.
- **STD-33.** The library's modules are those of the module
  table. Each holds the operations its description covers. The examples
  show what belongs in a module; they declare nothing, and decide for none
  whether it is core's or the library's (STD-8).
- **STD-34.** The operations table gives the contracts of the
  library's first operations: the six the [first example](first-example.md)
  needs. STD-36 says when they are declared. Each is
  HGL over the core exports its last column names.

## Module table

The addition of `std.log` to STD-33 and the [origin setting](source.md#alignment)
on STD-34's `every` are **proposed**.

| Module | Covers | For example |
| --- | --- | --- |
| `std.stream` | Streams over time: what a stream has published so far, and when a value is passed on, from one stream or several. These keep state or control activation, so they are temporal functions | `cumulative_sum`, `sample`; a count of ticks, dropping repeats, a lag, a delay, a gate, a merge, a fallback, running statistics |
| `std.collection` | A collection's members: building a collection and summarising one. Value functions where possible, lifted onto connections (STD-37). Some need core's `len`, `in` and `remove` | `sum`, `group_by`; a mean, the least and the greatest, an order, the position of a member |
| `std.source` | Streams made from constants and from the run's time (SOURCE-1) | `paced`, `every`, `timed`; one value at the start |
| `std.math` | Mathematics beyond core's basic operations. A native among them is agreed with the owner case by case (STD-2, STD-8) | `clip`, `exp`, `ln`, `log`, `normal_cdf` |
| `std.text` | Text. Natives where HGL cannot read a text's characters, by the same agreement. `find` searches `bytes` too (STD-14). | Splitting, searching, changing case, trimming, taking a part |
| `std.file` | Lines of a file, read once or followed. Natives, an adaptor among them, by the same agreement | The lines of one named file |
| [`std.csv`](csv.md) | One line of comma-separated values to its fields and back, for any struct. Natives, by the same agreement | `csv_fields`, `to_csv` |
| [`std.json`](json.md) (not declared yet) | A JSON text to a value and back, for any struct. Natives, by the same agreement | `from_json`, `to_json` |
| `std.socket` | TCP connections that read and write bytes, opened by the program or by others. A native adaptor, by the same agreement | `tcp_connect`, `tcp_listen`, `tcp_received`, `tcp_send` |
| [`std.log`](log.md) (proposed) | Formatting diagnostic lines | `log_line` |
| `std.testing` | A program's tests: value functions over a trace | `tick_values`, `tick_times`, `tick_offsets` |

A window needs no module: a `rolling_window` given to a value function is
the list it holds (FN-12), so `std.collection` serves it.

## Operations

The table gives agreed STD-34. [STDSTREAM-34](stream.md#running-statistics)
proposes replacing the single `cumulative_sum` function below with an
operator for compensated `f64` sums and the existing generic addition.

| Module | Declaration | Gives | Writes | Written over |
| --- | --- | --- | --- | --- |
| `std.stream` | `fn cumulative_sum<T>(value: atomic<T>) -> atomic<T> requires add_(T, T) -> T` | The sum of the values `value` has published | At each tick of `value` | `state`, `+` |
| `std.stream` | `operator sample<T>(trigger: signal, value: T) -> T` | The value `value` holds, read whole. `value` is a scalar, an enum, a list, a set, a dictionary or a struct; any other type rejects | At each tick of `trigger` at which `value` is read whole. A tick of `value` alone writes nothing | `modified`, `valid`, `all_valid` |
| `std.collection` | `fn group_by<K, V>(value: atomic<V>, key: atomic<K>) -> dict<K, atomic<V>>` | A dictionary that holds, under each key, the last value written under it. It removes no entry | At each tick of `value` while `key` is valid: the entry under the key `key` then holds. A tick of `key` alone writes nothing, and a value that ticks while `key` is not valid is dropped | `delta_value`, a dictionary's delta |
| `std.collection` | `operator sum<C, V>(items: C) -> V` | The sum of a list's members or of a dictionary's values; of none, zero | As a connection, at each tick of its collection the lift is given | `for`, `+` |
| `std.source` | `fn paced<T>(const values: list<delta<T>>, const period: duration) -> T` | Each of `values` in turn, and then nothing | The first one `period` after the start, the rest `period` apart | `yield` |
| `std.source` | `fn every(const period: duration) -> datetime` | Its evaluation time | Each `period`, the first one `period` after the start | `yield`, `clock` |

`std.source` also has the proposed `timed`, values at their own times
([STDSOURCE-10](source.md#values-at-their-own-times)).

A write is a `return` of that value in its cycle, and in a source a
`yield` of it (SOURCE-1). An input that is not atomic, returned as it is,
passes on only the delta it received, so `sample` returns the whole it has
read and not its input. Whether a write is a tick is the language's and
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
`std.collection`, `STDSOURCE` for `std.source`, `STDTESTING` for
`std.testing`, `STDMATH` for `std.math`, `STDTEXT` for `std.text`,
`STDFILE` for `std.file`, `STDCSV` for `std.csv`, `STDJSON` for `std.json`,
`STDSOCKET` for `std.socket`, and proposed
`STDLOG` for [`std.log`](log.md).

Under agreed STD-34, `cumulative_sum`, `group_by`, `paced` and `every` are functions. One body serves
every type (STD-17). `cumulative_sum` and `group_by` take what is held whole, an
`atomic<T>`, which a scalar is; a collection, a tuple or a struct is given
as an `atomic`. A tick of one publishes its whole value, a published null
of an `atomic<W?>` among them (TYPE-16), so `group_by` writes under its key
the value `value` holds, whatever `key` did since the tick before. Its key
is whole too: no key is read part published.

`sample` is an operator. Its candidates are for these kinds of `value`
only, and differ by what a whole read needs:

| `value` | Covers | Read where it is |
| --- | --- | --- |
| A scalar or an enum | `bool`, `i64`, `f64`, `str`, `bytes`, `date`, `time`, `datetime`, `duration`, `civil_datetime`, `timezone`, `zoned_datetime`, `zoned_time`, `tenor`, and every enum | `valid` |
| An unsized list | `list<V>`, any `V` | `valid` |
| A set | `set<E>`, any `E` | `valid` |
| A dictionary | `dict<K, V>`, any `K` and `V` | `valid` |
| A struct | Every struct | `all_valid` |
| A fixed list | `list<V, N>`, any `V` and `N` | `all_valid` |

Any other type has no candidate until one is added, and a call that gives
one rejects: a tuple, and a nullable value such as an `i64?`. A window is
not sampled: its result takes arrivals alone (TYPE-11).

```hgl
use std.stream::{sample}

fn price_at(beat: bool, price: f64) -> f64 => sample(beat, price)
fn pair_at(beat: bool, pair: tuple<i64, f64>) -> tuple<i64, f64> => sample(beat, pair)
```

`price_at` samples a scalar, read where `price` is `valid`. `pair_at`
rejects: no candidate takes a tuple.

`sum` is an operator: its candidates differ by collection, and a program
adds one for a type of its own. Its candidates are value candidates, for a `list<V>`,
a `list<V, N>` and a `dict<K, V>`, with V an `i64` or an `f64`. A fixed list has candidates of
its own, so that `[a, b]` of connections is a fixed list and waits for both. A set has none yet, and no set holds an `f64` (TYPE-1). Every member
is added from zero: a list's in its order, and a dictionary's values in
the order it gives, which the language does not fix (CTRL-12), so the last
digits of an `f64` sum of one may differ between implementations.

On a connection `sum` is the lift of those candidates and nothing else
(STD-19, FN-6). It is evaluated at each tick of its collection, and writes
the sum, an equal one included.

| Collection | The lift is given it | What is added |
| --- | --- | --- |
| `list<V>` | Where it is `valid` (FN-12) | Every position. One that holds no value is NaN for an `f64`, and so is the sum; for an `i64` the read fails the node (`value.unset_read`, TIME-1) |
| `list<V, N>`, `[a, b]` among them | Where it is `all_valid` (FN-12) | Every position |
| `dict<K, V>` | Where it is `valid` (FN-12) | The value of each entry that has one (TIME-1) |

A growing `list<i64>` that holds 1 and 3 with a gap between them so fails,
and gives no 4. A caller that wants the members that are valid added as
each changes writes core's `reduce(add_, items, 0)`, which is another
operation (RED-2).

`paced` and `every` require a period above zero:
`expect period > 0s raises "std.source.period"` (FN-20, STD-21). Their
timing rests on SOURCE-2 and SOURCE-3, whose timing sentences are proposed
in the language.
