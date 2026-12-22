# std.text

Status: STDTEXT-1 to STDTEXT-8, proposed. The name `split` and its native are
agreed (owner, 2026-12-22,
[hgl_std#1, comment 110248](https://hg-linux192.tail30a992.ts.net/forge/hhenson/hgl_std/issues/1#issuecomment-110248),
5). `split` is declared in [std.text](../hgl/std/text.hgl), its native in
[the part `native`](../hgl/std/text/native.hgl), and its tests are in
[tests/text.hgl](../tests/text.hgl).

`std.text` is the contract page of the module (STD-16). The
[library shape](library.md) says what a module is.

## What the module covers

Text: what is done with a text's characters (STD-33).

| Declaration | Gives |
| --- | --- |
| `const fn split(text: str, separator: str) -> list<str>` | The texts between the separators |

## Rules

- **STDTEXT-1.** Proposed. An operation belongs to `std.text` when it works on
  a text's characters and core does not hold it. It is a value function where
  possible (STD-37).

### split

```hgl
const fn split(text: str, separator: str) -> list<str>
    expect separator != "" raises "std.text.separator"
```

- **STDTEXT-2.** Proposed. `split` gives the text between the separators, in
  order, and keeps empty fields. Core's `join` with the same separator gives
  `text` back. An empty `text` gives `[""]`.
- **STDTEXT-3.** Proposed. It searches from the left, and matches do not
  overlap.
- **STDTEXT-4.** Proposed. An empty separator fails with
  `std.text.separator`, when FN-20 says.
- **STDTEXT-5.** Proposed. Text is matched exactly as written: no pattern, no
  change of case, no Unicode normalisation.
- **STDTEXT-6.** Proposed. `split` knows no quoting: a CSV field `"a,b"` is
  divided at its comma.
- **STDTEXT-7.** Proposed. On a connection `split` is its lift and nothing
  else (STD-19, FN-6): once every input is valid, it writes at each tick of
  one, an equal result included.

A record divided into its fields:

```hgl
use std.text::{split}

fn fields(line: str) -> list<str> => split(line, ",")

assert split("ABC,10.5", ",") == ["ABC", "10.5"]
assert eval fields(line: ["a,b", _, "c"]) == [["a", "b"], _, ["c"]]
```

## Natives

`split` needs one native (STD-23). The behaviour is not core's: core has no
operation that reads a text's characters, so HGL over core cannot divide a
text, and the library writes no stand-in for one (STD-8).

```hgl
native const fn split_text(text: str, separator: str) -> list<str>
```

- **STDTEXT-8.** Proposed. `split_text` is private to `std.text`. A native
  declaration takes no `expect` (FN-20), so `split` makes the check, and
  `split_text` is called with a separator that is not empty.

A provider supplies `split_text` as STDTEXT-2, STDTEXT-3, STDTEXT-5 and
STDTEXT-6 say. It keeps no state and does no input or output. The provider
for hgraph is
[native/hgraph/std/text.cpp](../native/hgraph/std/text.cpp), against the
header [`hgl prepare`](../native/hgraph/std/text.hpp) writes.

## Core boundary

Core supplies `str`, `list` and `join`. `split` adds the check of its
separator, over `split_text`.
