# Library shape

## Status

Agreed: STD-7 to STD-31, by the owner on 2026-12-11. The owner's answers
they record are on [hgl_std#1](https://hg-linux192.tail30a992.ts.net/forge/hhenson/hgl_std/issues/1), and STD-10's ruling on
[hgl_core#395](https://hg-linux192.tail30a992.ts.net/forge/hhenson/hgl_core/issues/395).
That agreement covers the rules as they then stood. Agreed since, by the
owner on 2026-12-18: in STD-24, a release states the compiler release it was
built on
([hgl_std#32, comment 83804](https://hg-linux192.tail30a992.ts.net/forge/hhenson/hgl_std/issues/32#issuecomment-83804)),
in the `[library]` table of `hgl.toml`
([hgl-project#401, comment 84559](https://hg-linux192.tail30a992.ts.net/forge/hhenson/hgl-project/issues/401#issuecomment-84559));
in STD-25, the compiler carries none of the library and a project names it
in its `hgl.toml`
([hgl_std#32, comment 83974](https://hg-linux192.tail30a992.ts.net/forge/hhenson/hgl_std/issues/32#issuecomment-83974),
and the same comment of hgl-project#401).
Proposed, in STD-24: the key `compiler`, the tie to STD-31, the minimum,
and that the file holds no release number. None is the owner's words; the
minimum is the operator's reading in the first record. Proposed, in STD-25:
that a release is the repository at its tag, the manifest's keys, and how a
release is fetched, which are the project's LIB rules.

Changed by the owner's answers of 2026-12-22: STD-10 and STD-17
([hgl_std#1, comment 110248](https://hg-linux192.tail30a992.ts.net/forge/hhenson/hgl_std/issues/1#issuecomment-110248),
8 and 9), and STD-20
([comment 110500](https://hg-linux192.tail30a992.ts.net/forge/hhenson/hgl_std/issues/1#issuecomment-110500),
[comment 110549](https://hg-linux192.tail30a992.ts.net/forge/hhenson/hgl_std/issues/1#issuecomment-110549)).
Changed by the owner's decision Q7 of 2026-12-21 on
[hgl_std#39](https://hg-linux192.tail30a992.ts.net/forge/hhenson/hgl_std/issues/39):
STD-30 and STD-31.
Changed by the design that the owner agreed on 2026-12-24
([hgl_std#88](https://hg-linux192.tail30a992.ts.net/forge/hhenson/hgl_std/issues/88)):
STD-10 says TCP connections, not a TCP client.
Proposed: STD-38 and STD-39. The owner asked for settings that leave each
end of a range open or closed, closed at `begin` and open at `end` by
default
([comment 110487](https://hg-linux192.tail30a992.ts.net/forge/hhenson/hgl_std/issues/1#issuecomment-110487),
[comment 110489](https://hg-linux192.tail30a992.ts.net/forge/hhenson/hgl_std/issues/1#issuecomment-110489),
2026-12-22). The one setting `closed` and its four values are the
operator's, under the owner's rules (note 151131).

Proposed: STD-40, under the owner's rule of 2026-12-29 that statistical
and mathematical correctness guide the library
([hgl_std#162](https://hg-linux192.tail30a992.ts.net/forge/hhenson/hgl_std/issues/162)).

Proposed: STD-41 through STD-64.

Rule IDs of the language and of core are theirs:
[language](https://github.com/hhenson/hgl_spec),
[core](https://github.com/hhenson/hgl_core).

## Scope

```mermaid
flowchart TB
    P[Program] -->|use std.name| S[hgl_std: HGL over core by default]
    P -->|prelude| C[hgl_core: the basic operations, natives by default]
    S -->|prelude, use| C
    C --> I[Implementation: compiler, engine, native providers]
```

- **STD-7.** Core holds what a syntax form binds, what a run
  wires, and the basic operations, basic mathematics among them. An
  operation beyond those is the library's, and by default it is one a
  program could have written: HGL over core's exports. Where that line
  falls for an operation, the owner agrees case by case (STD-8). What core
  exports stays core's.
- **STD-8.** A native, core's or the library's own, is proposed when a
  practical example needs it, and not before: the owner's answer D.
  An operation that needs a native is not written here
  another way: no HGL approximation stands in for what a platform
  computes. A basic one is core's: the library proposes it in core's
  tracker and builds on it once core declares it. One whose behaviour is
  truly not core's, advanced mathematics for example, may stand in the
  library's module for its subject with a native of its own: the exception
  of STD-2, in the form of STD-23. Which of the two an operation is, the
  owner agrees, case by case, when the native is proposed.
- **STD-9.** The library is general: each operation serves a
  program of any subject. What belongs to one subject, a pricing model, an
  order book, a venue's protocol, is another library's.
- **STD-10.** The library's first adaptors are a file reader and TCP
  connections, in `std.file` and `std.socket`. They rest on core's contract for
  outside events (CSVC-9).
- **STD-11.** A module that requires no native runs unchanged on
  an implementation that conforms to core: it has no provider part and no
  source for one target. A module with an agreed exception runs where a
  provider supplies the natives its contract lists (STD-23), and nowhere
  else. An implementation may compile a declaration any way that keeps
  every observation (RUN-5).

## Modules and imports

- **STD-12.** A module is `std.<name>`: one level below `std`,
  named in the singular for its subject. There is no module `std`.
- **STD-13.** Nothing of the library is bound without a `use`. A
  program imports what it names, `use std.stream::{sample}`, or qualifies
  it, `use std.stream as stream`. The library adds nothing to the prelude
  and takes no prelude name (UNIT-11, UNIT-12).
- **STD-14.** A name means one thing: the owner's answer B. It
  is exported by one module of the library, so two selective imports from
  the library never collide.
- **STD-15.** A module imports modules of core and of the
  library, and nothing else. Core's mandatory module it has through the
  prelude.
- **STD-16.** `hgl/` is the library's one source root.
  `hgl/std/<name>.hgl` is the module `std.<name>`; further files of that
  module are its parts, `hgl/std/<name>/<part>.hgl`. `spec/<name>.md` is
  the module's contract. Its rules have a family of their own, `STD` and
  the module's name: `STDSTREAM-1` is the first rule of `std.stream`.

## Declarations

- **STD-17.** An export is a function where one body serves every
  type its `requires` admits, read through named operator requirements
  (GEN-16). It is an operator where its candidates differ by type, or where
  a program gives it a type of its own by adding a candidate (GEN-4).
  Where an operation works on the T inside a `T?` or a
  `result<T, error>`, its support for them is one more candidate, which
  takes it whole, tests it and gives the rest to the candidate for T. Where
  T has none, neither have they. A function that stores or forwards its
  value whole needs no such candidate: its one body takes them as it takes
  any type. Where the module is an adaptor's, an export may also be a
  service, a channel or an adaptor.
- **STD-18.** The library adds a candidate to an operator of core
  only for a type the library declares. No candidate of the library changes
  what a call over the language's and core's types selects (STD-3).
- **STD-19.** An aggregate of a collection's members and one of a stream's
  values take different names. `sum` is of a collection's members, lifted
  onto connections, and `cumulative_sum` of a stream's values, and so for a
  mean, a least and a greatest: the owner's answer B. Every
  operation that has a meaning for ordinary values is a value function or
  a value candidate, and its use on connections is its lift (FN-6): the
  library writes no temporal candidate beside it. A temporal body is
  written for what is of the stream itself: its ticks, its time, what it
  keeps. An operation over a stream's history takes a name of its own.
- **STD-20.** A name is the one the best-known libraries use for the
  operation, written in `snake_case`: `split`, `cumulative_sum`, `exp`,
  `ln`. Where they share a short form, that form is the name. Where they
  differ, the name is the one most of them use. Where they have none, the
  name is whole words. A reserved word, and a name that core or the library
  already uses for something else, cannot be taken (STD-14). No name ends
  in an underscore: that form is for the identities core binds to syntax.

  What a function works on is a parameter. What sets how it works is a
  configuration parameter (FN-18), written in braces:
  `log{base: 10}(value)`. Core's `slice{closed: .both}(text, 2, 5)` is
  another example. A configuration parameter has a default where one value
  is the usual one, and uses the core enum where core supplies one. What is fixed where the graph is built is
  `const`.

  Note, not a rule: the compared libraries are Python, NumPy, pandas,
  Polars, SciPy, RxPY, kdb+, Rust, C++ and Java, and hgraph for the stream
  operations. A proposal for a new export gives the comparison (the owner,
  [comment 110248](https://hg-linux192.tail30a992.ts.net/forge/hhenson/hgl_std/issues/1#issuecomment-110248),
  7).
- **STD-21.** A module declares its failure codes in its one
  `errors` block (ERR-16), each `std.<name>.<condition>`. A declaration
  states what it needs of a call with `requires` and `expect` (FN-20). It
  adds no tolerance, rounding or fallback a call does not ask for.
- **STD-22.** Every export has a documentation comment in the
  language's form (SDOC-1 to SDOC-10), written as core writes its own:
  what it gives, when it ticks, what it needs valid, the rules it rests on,
  and an example that runs.

## Statistics

- **STD-40.** Proposed. A statistic is defined by the quantity it estimates
  or computes. Its contract page gives that quantity as a formula, and its
  implementation computes the formula in a numerically stable way. Where
  usual definitions differ, the contract takes the one that follows from
  the stated quantity and explains the choice in one sentence. For example,
  an exponential mean uses the weights of the discounted sum of squares it
  minimises, so the first value gets no extra weight.

  A setting is provided where two definitions answer different questions,
  as with `ddof`. A different result from another system is no reason to
  choose a definition or a default, or to add a setting. Expected values
  in tests come from the formula by exact arithmetic or from an independent
  reference, never from the code under test or an older system.

## Ranges

Core defines `slice` and `ClosedEnds` (IDX-10). These rules are for the
library's own functions that take a range.

- **STD-38.** Proposed. A function that takes a range names its ends
  `begin` and `end`. It takes one setting, `closed`, of core's enum
  `ClosedEnds`: `.begin`, the default, holds `begin` and not `end`; `.end`
  holds `end` and not `begin`; `.both` holds both ends; `.neither` holds
  neither. The default is the language's own range, `begin..<end`
  (EXPR-16).
- **STD-39.** Proposed. Where the ends are positions in a sequence, they are
  found and applied as core's `slice` does (IDX-10).

## Natives

By default the library declares none (STD-2). Those it declares are those of
[std.math](math.md), [std.text](text.md), [std.file](file.md),
[std.csv](csv.md) and [std.socket](socket.md), whose pages list them.

- **STD-23.** A proposal for an exception to STD-2 states why the
  operation's behaviour is not core's (STD-8), and gives its contract page,
  its `native` declaration, and what a provider must supply. Once the
  owner agrees it, the declaration stands in the part `native` of its
  module, `hgl/std/<name>/native.hgl`, and nowhere else, and the module's
  contract lists it under a heading `Natives`. A contract with no such
  heading requires none.

## Releases

- **STD-24.** A release is a tag of this repository in the project's
  release format, `YEAR.MONTH.COUNT` with no prefix: the year and
  the month it is made in, and its count among the library's releases of
  that month, from 1. `2026.12.1` is the first of December 2026. It names
  the one release pair of the language and core (FND-11) it is written
  against, and is used with a compiler that names the same pair. With any
  other pair nothing is claimed. The owner's answer E. The release states
  the compiler release it was built on, in the `[library]` table of
  `hgl.toml` at the top of this repository: the owner, 2026-12-18. Proposed:
  the key is `compiler`. That compiler release is the one its tests passed
  on (STD-31), and it is the release's minimum (FND-12). The file holds no
  number of the release: the tag is the number.
- **STD-25.** The compiler carries none of the library. A project names it
  in its `hgl.toml`, and can name a release by `std` alone, with no address.
  The release it names is a minimum, and its builds receive as source the
  release that the project's LIB rules select: the owner, 2026-12-18.
  A release is source, and no built artifact, and a build may be given its
  `hgl/` tree as a source root: the owner's answer E. A build that does
  not name the library has none of it. Proposed: a release is this
  repository at its tag, its `hgl.toml` names `hgl` as its source root and
  `tests` as its test root, and it is fetched as the project's LIB rules
  say.
- **STD-26.** Between releases the library pins one core commit,
  the submodule `spec/hgl_core`, and with it the language revision core
  pins. A release's pin is its pair's.
- **STD-27.** A release's number is the library's own. It is no compiler's
  and no pair's, and it tells when the release was made, not what it
  changes. A release needs no compiler release, so several may name one
  pair: the greatest number among them is the latest. The owner's answer
  E. A release's notes state its pair, each export it removes or
  renames, each change a correct program observes, and each export or
  module it adds.

## Tests

- **STD-28.** The library's tests check what its contracts add to
  core. Each rule of a module's contract has a test that names it and fails
  without it. No test restates a rule of core. A failure that is core's
  behaviour is reported to core, where its conformance case belongs
  (STD-5), and the library works round none.
- **STD-29.** A module's tests are of two kinds. Each export's
  comment has an example that runs (SDOC-9): its common use. The module
  `std_tests.<name>`, in `tests/<name>.hgl`, imports the library as a
  program does and holds the rest: silence, equal ticks, an input that is
  not valid, an empty collection, start and stop, and each failure. A
  test's comment ends with `Rules:`, as a case of core does.
- **STD-30.** A test is value code or an `eval` over written
  traces. None reads a wall clock, waits in real time, or declares a
  native. The exception is the real-time checks of a native adaptor: they
  run against a scripted file or a scripted peer, and never sleep.
- **STD-31.** A release passes every test on one implementation at
  its pair, built with core's source at the pin, and names that
  implementation. The library claims no conformance of an implementation:
  core's packs are that evidence. The real-time checks of a native adaptor
  (STD-30) pass on every target its provider supports.

## Common contracts

- **STD-41.** Proposed. Raw parts are properties (`quote.bid`). Logic is a function (`mid(quote)`).
- **STD-42.** Proposed. `cumulative_` covers every value so far, `ewm_` weights
  exponentially, `arg_` gives a place, `is_` gives a boolean, and `to_x` and
  `from_x` write and read a text form.
- **STD-43.** Proposed. Ordering accepts any type with `<=>`. A program need
  supply only that comparison (`compare_`, hgl_spec#706). Keep the special NaN rules for `f64`.
- **STD-44.** Proposed. Where no setting value is usual, require the setting.
- **STD-45.** Proposed. The only exception to STD-40 for reproducing old figures
  is a documented NumPy or pandas compatibility option. Name it for its effect,
  as in `median_unbiased`.
- **STD-46.** Proposed. With too few samples for a defined result, give NaN
  for a numeric result that supports it, null for a place, key or optional
  extremum, and an empty collection for a collection. On empty input
  `min` and `max` give NaN for `f64` and null for other ordered types
  ([STDCOLLECTION-37](collection.md#order-and-position)).
  A temporal statistic writes nothing. An empty sum has a defined identity.
- **STD-47.** Proposed. Keep four states distinct. A lift waits for validity.
  Null is deliberate absence, passed through or without a candidate. NaN is
  undefined arithmetic and propagates through statistics. An outside failure
  is an `err` value the caller can filter. Never convert between these states
  without an explicit request.
- **STD-48.** Proposed. A tick's time is its evaluation time. Pass a sender's
  time explicitly as data to an operation that uses it.
- **STD-49.** Proposed. Read only evaluation time. Never consult `clock.now`
  or the host zone.
- **STD-50.** Proposed. An instant is a UTC `datetime`. Use zones for civil
  time and name the boundary of each day explicitly.
- **STD-51.** Proposed. Each export comment has a `Holds:` line stating
  nothing, a fixed number of values, n values, a duration's values, or
  unbounded state with its practical limit (such as arrivals between triggers).
- **STD-52.** Proposed. State restarts with the language's instance lifetime,
  including branch entry and key re-entry. No reset input.
- **STD-53.** Proposed. Say whether ticks or elapsed time count. Offer both
  forms where meaningful. Equal publications count separately and spacing is arbitrary.
- **STD-54.** Proposed. Count each observation once in a duration window.
  Weighting by time held requires a separate name.
- **STD-55.** Proposed. Live outside data enters only through services. Replay
  changes the adaptor of the same service and preserves the graph, including
  timed reference data.
- **STD-56.** Proposed. Data read before a run is constant for that run.
- **STD-57.** Proposed. Record and play each row at its evaluation time.
  Select another time field explicitly once at history input. Preserve any
  freedom the language leaves in traversal order (CTRL-12).
- **STD-58.** Proposed. Check settings at graph construction and arguments at
  the call (FN-20). Report outside failures through `result` without failing the node.
- **STD-59.** Proposed. The first sentence of a tick-dropping export's comment says what it drops.
- **STD-60.** Proposed. Test statistics on empty, singleton, constant, NaN,
  infinite and large-offset small-spread inputs, plus unequal lengths for pairs.
- **STD-61.** Proposed. Test each stream function under `map` with a key leaving
  and returning. Keep tests smaller than the operation they cover.
- **STD-62.** Proposed. Version any quoted NumPy or pandas figure. Tests never call Python.
- **STD-63.** Proposed. Give each statistic's formula, corresponding NumPy,
  pandas and Polars names and any result difference in its comment.
- **STD-64.** Proposed. The README links the index generated by `hgl doc` instead of maintaining a list of exports.

## Examples

Illustration, complete module (STD-13, STD-17), over the library's
[first modules](modules.md). A program imports two operations, and gives
one a type of its own:

```hgl
module examples.ledger

use std.collection::{sum}
use std.stream as stream

struct Money { minor: i64 }

impl const fn sum(items: list<Money>) -> Money {
    var total = 0
    for item in items { total += item.minor }
    return Money(minor: total)
}

fn balance(change: i64) -> i64 => stream::cumulative_sum(change)
```

`sum` is an operator, so `examples.ledger` adds its candidate for a list of
`Money`. Under agreed STD-34, `cumulative_sum` is a function taking any type that has
`+`, held whole. Deliberate rejection: `export fn map(value: i64) -> i64`
in a module of the library, a prelude name (`name.duplicate`, UNIT-12). Not
admitted in a module of the library, though the language takes each:
`impl const fn add_(lhs: i64?, rhs: i64?) -> i64?`, a candidate of core's
operator over the language's types (STD-18), and
`native const fn sqrt(value: f64) -> f64` with no agreed exception (STD-2,
STD-23). No execution is claimed.

## Core boundary

Core supplies the prelude, all runtime conformance, the basic operations
and, by default, every native declaration (STD-2). A native for behaviour
that is not core's stands in the library's module, once the owner agrees
it (STD-8, STD-23). The library requires core's exports as their contracts
state them. Of an implementation it requires nothing beside core, but for
the natives an agreed exception lists (STD-23).
