# std.text

Status: STDTEXT-1 to STDTEXT-23, proposed. The names of the functions and
their natives are agreed (owner, 2026-12-22,
[hgl_std#1, comment 110248](https://hg-linux192.tail30a992.ts.net/forge/hhenson/hgl_std/issues/1#issuecomment-110248),
5 and 6). `find` for `bytes` and its native are agreed too (owner, 2026-12-24,
[hgl_std#88, comment 161936](https://hg-linux192.tail30a992.ts.net/forge/hhenson/hgl_std/issues/88#issuecomment-161936)).
For the setting of `slice`, see the status of the
[library shape](library.md). The functions are declared in
[std.text](../hgl/std/text.hgl), their natives in
[the part `native`](../hgl/std/text/native.hgl), and their tests are in
[tests/text.hgl](../tests/text.hgl).

`std.text` is the contract page of the module (STD-16). The
[library shape](library.md) says what a module is.

## What the module covers

Text: what is done with a text's characters (STD-33). `find` searches `bytes`
too, since a name has one module (STD-14).

| Declaration | Gives |
| --- | --- |
| `const fn split(text: str, separator: str) -> list<str>` | The texts between the separators |
| `operator slice<S>{closed: ClosedEnds = .begin}(sequence: S, begin: i64, end: i64? = null) -> S` | The part between two positions |
| `enum ClosedEnds { begin, end, both, neither }` | The ends that a range holds (STD-38) |
| `operator find<S>(sequence: S, sought: S) -> i64?` | The position of the first match, or null |
| `const fn contains(text: str, sought: str) -> bool` | True where there is a match |
| `const fn starts_with(text: str, prefix: str) -> bool` | True where the text starts with `prefix` |
| `const fn trim(text: str) -> str` | The text without the white space at its ends |
| `const fn lower(text: str) -> str` | The text in lower case |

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

### slice

```hgl
impl const fn slice{closed: ClosedEnds = .begin}(sequence: str, begin: i64, end: i64? = null) -> str
```

- **STDTEXT-9.** Proposed. `slice` gives the characters of a text from the
  position `begin` to the position `end`. Which ends it holds is STD-38, and
  what it does at the text's edges is STD-39.
- **STDTEXT-10.** Proposed. `closed` is fixed where a graph is built
  (EXPR-14). `begin` and `end` may each be a connection.
- **STDTEXT-11.** Proposed. `slice` is an operator, so that another type of
  sequence can take the name (STD-17). `std.text` has the candidate for `str`.
- **STDTEXT-12.** Proposed. A position in a text, here and in `find`, counts
  characters, Unicode code points, from 0, and not bytes. A position in
  `bytes` counts octets, from 0.

| `slice` of `"abcdef"` | Result |
| --- | --- |
| `slice("abcdef", 2, 5)` | `"cde"` |
| `slice{closed: .both}("abcdef", 2, 5)` | `"cdef"` |
| `slice("abcdef", -2)` | `"ef"` |
| `slice("abcdef", 4, 99)` | `"ef"` |
| `slice("abcdef", 5, 2)` | `""` |

### find, contains and starts_with

```hgl
impl const fn find(sequence: str, sought: str) -> i64?
impl const fn find(sequence: bytes, sought: bytes) -> i64?
```

- **STDTEXT-13.** Proposed. `find` gives the position of the first match of
  `sought` in a text or in `bytes`, or null where there is none. An empty
  `sought` is found at 0. In `bytes` a match may lie in several blocks: where
  one begins and ends changes no result (TYPE-1).
- **STDTEXT-23.** Proposed. `find` is an operator, so that another type of
  sequence can take the name (STD-17). `std.text` has the candidates for `str`
  and `bytes`.
- **STDTEXT-14.** Proposed. `contains` is true where `find` gives a position,
  and `starts_with` where it gives 0. Both are true for an empty second
  argument.

`split` divides at every separator. To divide at the first one only:

```hgl
use std.text::{find, slice, trim}

const fn key_of(setting: str) -> str? {
    let at = find(setting, "=")
    if at == null { return null }
    return trim(slice(setting, 0, at))
}

assert key_of("path = a=b") == "path"
```

### trim

- **STDTEXT-15.** Proposed. `trim` removes the white space at both ends of a
  text and none inside it. White space is Unicode's property `White_Space`:
  U+0009 to U+000D, U+0020, U+0085, U+00A0, U+1680, U+2000 to U+200A, U+2028,
  U+2029, U+202F, U+205F and U+3000.

### All but split

- **STDTEXT-16.** Proposed. `find`, `contains` and `starts_with` match text
  exactly as written, as STDTEXT-5 says of `split`. `find` matches `bytes`
  octet by octet.
- **STDTEXT-17.** Proposed. On a connection `slice`, `find`, `contains`,
  `starts_with`, `trim` and `lower` are each their lift and nothing else
  (STD-19, FN-6), as STDTEXT-7 says of `split`.

### lower

- **STDTEXT-19.** Proposed. `lower` gives the lower case of every character
  that has one, by the full mapping of Unicode 18.0.0. It may change a text's
  length: `"İ"` becomes `"i"` and U+0307.
- **STDTEXT-20.** Proposed. The Greek capital sigma becomes `ς` at the end of
  a word and `σ` elsewhere, by Unicode's condition `Final_Sigma`.
- **STDTEXT-21.** Proposed. `lower` never follows the computer's language.
  Unicode's mappings for Turkish, Azeri and Lithuanian are not used.
- **STDTEXT-22.** Proposed. `lower` is for text to be compared or shown in
  lower case, and is no case folding: `lower("ß")` is `"ß"`, and
  `lower("SS")` is `"ss"`.

## Natives

Each native is one that STD-23 admits. The behaviour is not core's: core has
no operation that gives a part of a text, so HGL over core cannot divide or
search one, and the library writes no stand-in for one (STD-8). Core has no
search, of a text or of `bytes`.

```hgl
native const fn split_text(text: str, separator: str) -> list<str>
native const fn slice_text(text: str, holds_begin: bool, holds_end: bool, begin: i64, end: i64?) -> str
native const fn find_text(text: str, sought: str) -> i64?
native const fn find_bytes(data: bytes, sought: bytes) -> i64?
native const fn trim_text(text: str) -> str
native const fn lower_text(text: str) -> str
```

- **STDTEXT-8.** Proposed. `split_text` is private to `std.text`. A native
  declaration takes no `expect` (FN-20), so `split` makes the check, and
  `split_text` is called with a separator that is not empty.
- **STDTEXT-18.** Proposed. `slice_text`, `find_text`, `find_bytes`,
  `trim_text` and `lower_text` are private to `std.text`, and do the work of
  `slice`, `find`, `trim` and `lower`. `slice_text` is told by two flags which
  ends the range holds, and an `end` of null is the text's end whatever they
  say.

A provider supplies:

| Native | As these say |
| --- | --- |
| `split_text` | STDTEXT-2, STDTEXT-3, STDTEXT-5, STDTEXT-6 |
| `slice_text` | STD-39, STDTEXT-9, STDTEXT-12 |
| `find_text` | STDTEXT-12, STDTEXT-13, STDTEXT-16 |
| `find_bytes` | STDTEXT-12, STDTEXT-13, STDTEXT-16 |
| `trim_text` | STDTEXT-15 |
| `lower_text` | STDTEXT-19 to STDTEXT-22 |

None keeps state or does input or output. The provider for hgraph is
[native/hgraph/std/text.cpp](../native/hgraph/std/text.cpp), against the
header [`hgl prepare`](../native/hgraph/std/text.hpp) writes.

C++ has no lower case for Unicode that is the same on every computer, so the
provider holds [a table](../native/hgraph/std/lower_table.hpp).
The [Unicode data test](../tests/unicode/README.md) checks the table against
the three pinned Unicode files.

## Core boundary

Core supplies `str`, `bytes`, `list` and `join`. `split` adds the check of its
separator, over `split_text`. `contains` and `starts_with` are HGL over
`find`.
