# std.json

Status: agreed by the owner on 2027-01-01
([hgl_std#215](https://hg-linux192.tail30a992.ts.net/forge/hhenson/hgl_std/issues/215)):
one reader and one writer for JSON, for any struct. The rules, STDJSON-1 to
STDJSON-9, are proposed. Nothing is declared yet: both functions need a native
that is given the description of a type, and the module lands with them (STD-32).

`std.json` is the contract page of the module (STD-16).

| Declaration | Gives | Elsewhere |
| --- | --- | --- |
| `const fn from_json<R>{allow_unknown: bool = false}(text: str) -> result<R, error>` | A JSON text as a value | Python `json.loads`, Spark SQL `from_json` |
| `const fn to_json<R>(value: R) -> str` | A value as a JSON text | Python `json.dumps`, pandas `to_json` |

## Natives

```hgl
export native const fn from_json<R>{allow_unknown: bool = false}(text: str) -> result<R, error>
export native const fn to_json<R>(value: R) -> str
```

An exception to STD-2: JSON is a format of data, and no basic operation of core's
(STD-8, STD-23). `from_json` is a native because HGL cannot make a struct from
fields found as the program runs. `to_json` is one too. HGL can go through
the fields of a struct, as `to_csv` does, and that is enough for a flat row. A JSON
value is nested. From the description of its type the provider goes down through
structs, lists, tuples, dictionaries and nullables to any depth, writes each value
by STDJSON-2 and STDJSON-3 and escapes each text. Where a type is none of
STDJSON-1, the call rejects with the field that holds it.

## Rules

- **STDJSON-1.** Proposed. A value and its JSON correspond as follows. Another type rejects where the call is compiled, with the field that holds it.

  | HGL | JSON |
  | --- | --- |
  | A struct | An object, a member for each field, in the struct's order |
  | `list<T>`, `list<T, N>`, a tuple | An array |
  | `dict<str, T>` | An object |
  | `str` | A string |
  | `bool` | `true`, `false` |
  | `i64`, `f64` | A number |
  | An enum | A string, the member's name |
  | `date`, `time`, `datetime`, `duration` | A string, its text by FMT-5 |
  | `T?` | `null`, or the JSON of its value |

- **STDJSON-2.** Proposed. `to_json` writes one line with no white space between its parts. It writes every field, a null one too. Characters outside ASCII are written as they are.
- **STDJSON-3.** Proposed. Numbers keep their value: an `i64` has all its digits, and an `f64` the shortest text that reads back as it. NaN and the infinities are the tokens `NaN`, `Infinity` and `-Infinity`, as Python writes and reads them: a `null` would turn one state into another (STD-47).
- **STDJSON-4.** Proposed. What `from_json` reads is JSON as RFC 8259 defines it, and the three tokens of STDJSON-3 wherever a value may stand, in a skipped member too. "JSON" on this page means that. The members of an object come in any order. An `i64` takes a number whose exact value is whole and fits, `1e3` and `1.0` among them. An `f64` takes the nearest `f64`, a tie to the even one, so a number too small is zero; it takes the three tokens too. A finite number that rounds beyond the greatest `f64`, `1e400`, is `std.json.field`, and so is a token for any type but an `f64`. A nullable takes `null`, and any other value as the type inside it does: an `f64?` takes the three tokens too. In a skipped member a number may have any size.
- **STDJSON-5.** Proposed. A field with no member has its default, or null where it is nullable and has none. Any other is `std.json.missing_field`.
- **STDJSON-6.** Proposed. A member that the struct lacks is `std.json.unknown_field`, in a nested struct too, unless `allow_unknown` is true. Then it is skipped, and its text must still be JSON.
- **STDJSON-7.** Proposed. A member that an object has twice is `std.json.field`.
- **STDJSON-8.** Proposed. A failure of `from_json` is an `err`, and never ends the run.

  | Code | When |
  | --- | --- |
  | `std.json.syntax` | The text is not one JSON value, or has more after it |
  | `std.json.field` | A value is none of its field's type, or a number its type cannot hold |
  | `std.json.missing_field` | STDJSON-5 |
  | `std.json.unknown_field` | STDJSON-6 |

  The message gives three things:

  - The line within the text, from 1: where the value at fault starts. For a missing member it is the line of the `}` that ends its object, and for `std.json.syntax` the line at which the text stops being JSON.
  - The path of the field, `legs[1].price`. For a missing member it is the path that it would have. For `std.json.syntax` it is that of the innermost value being read. Where that is the whole text there is no path, and the message says `the value`.
  - The text found there, cut after 200 bytes and never inside a character. A missing member has none, and the message says `no member`. At the end of the text it says `the end of the text`.
- **STDJSON-9.** Proposed. On a connection both are their lifts (STD-19, FN-6).

## Example

Not compiled: `from_json` is not declared yet.

```hgl
/** A fill from one JSON message of a venue. */
export fn fills_of(message: str) -> result<Fill, error> => from_json<Fill>{allow_unknown: true}(message)
```
