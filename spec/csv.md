# std.csv

Status: agreed by the owner on 2027-01-01
([hgl_std#215](https://hg-linux192.tail30a992.ts.net/forge/hhenson/hgl_std/issues/215)):
one reader and one writer for CSV lines, for any struct. The rules, STDCSV-1 to
STDCSV-12, are proposed. All but `from_csv` is in [std.csv](../hgl/std/csv.hgl),
with its natives in [the part `native`](../hgl/std/csv/native.hgl) and its tests
in [tests/csv.hgl](../tests/csv.hgl). `from_csv` is a contract alone: it is
declared once a native can be given the description of a type (STD-32).

`std.csv` is the contract page of the module (STD-16).

| Declaration | Gives | Elsewhere |
| --- | --- | --- |
| `const fn csv_fields{separator: str = ",", quote: str = "\""}(line: str) -> result<list<str>, error>` | The fields of a line | Python `csv.reader` |
| `const fn csv_line{separator: str = ",", quote: str = "\""}(fields: list<str>) -> str` | The line of some fields | Python `csv.writer` |
| `operator csv_text<T>(value: T) -> str` | The text of one field | |
| `const fn to_csv<R>{separator: str = ",", quote: str = "\""}(row: R) -> str` | A struct as a line | pandas `to_csv`, Spark SQL `to_csv` |
| `const fn csv_header<R>{separator: str = ",", quote: str = "\""}(row: R) -> str` | The names of a struct's fields as a line | pandas `to_csv(header=True)` |
| `const fn from_csv<R>{separator: str = ",", quote: str = "\""}(line: str) -> result<R, error> requires R in struct` | A line as a struct. Not declared yet | pandas `read_csv`, Spark SQL `from_csv` |

## Natives

```hgl
struct SplitFields {
    fields: list<str>
    problem: str?
}

native const fn split_fields(line: str, separator: str, quote: str) -> SplitFields
native const fn join_fields(fields: list<str>, separator: str, quote: str) -> str
```

An exception to STD-2: CSV is a format of files, and no basic operation of core's
(STD-8, STD-23). HGL can walk a text, with `len` and `text[i:i+1]`, but makes a
text for each character. A native reads the line in one pass. They are private.
`csv_fields` and `csv_line` check the settings and call them. A provider gives
`problem`, the message of STDCSV-4, where the line cannot be divided.
`from_csv` will be a native too.

## Rules

- **STDCSV-1.** Proposed. The module works on one line, without its line end. Files and streams of lines are `std.file`'s.
- **STDCSV-2.** Proposed. `separator` and `quote` are each one character, differ, and are neither CR nor LF. Anything else fails with `std.csv.setting`, as FN-20 says: `csv_fields` gives it as an `err`, and the functions that give a text raise it.
- **STDCSV-3.** Proposed. A field that starts with the quote is quoted: it ends at the next single quote, keeps separators and line ends, and holds one quote for each two. Any other field is taken as written, with its white space and any quote inside it. An empty line is one empty field.
- **STDCSV-4.** Proposed. A quote that does not close, or text between the closing quote and the next separator, is an `err` with the code `std.csv.quote`. The message gives the field's position from 1, its text and the line; each text is cut after 200 bytes. Python's reader takes such text into the field, which hides a damaged line.
- **STDCSV-5.** Proposed. `csv_line` quotes a field that holds the separator, the quote, a CR or an LF, and no other. `csv_fields` with the same settings gives the same fields back, but for an empty list, whose line reads as one empty field. That line, and the line of a row of one empty field, is zero bytes: in a file it is a line only with its line ending (STDFILE-3), so without one that row is lost at the end of the file. `std.file` ends a line at each LF alone, so a row whose fields hold *n* LFs in all is read as *n* + 1 lines, and a CR directly before one is lost. A CR elsewhere divides nothing.
- **STDCSV-6.** Proposed. On connections the functions are their lifts (STD-19, FN-6). An `err` is a value and does not end the run.
- **STDCSV-7.** Proposed. `csv_text` has candidates for `str`, `bool`, `i64`, `f64`, `date`, `time`, `datetime` and `duration`, with the text of FMT-5, and for an enum, with its member's name. A program adds a candidate for a type of its own. A list, a dictionary and a nested struct have none, so a row that holds one rejects.
- **STDCSV-8.** Proposed. A null is an empty field. So is an empty `str`: a `str?` that holds one reads back as null.
- **STDCSV-9.** Proposed. `to_csv` writes the fields in the struct's order, inherited ones first, each as `csv_text` gives it.
- **STDCSV-10.** Proposed. `csv_header` writes the fields' names in the order of `to_csv`. Only the type of its argument is used.
- **STDCSV-11.** Proposed. `from_csv` takes a struct whose fields have the types that STDCSV-7 names for the library, or are nullable ones of these. Another field type rejects where the call is compiled, also where a program has a `csv_text` for it: such a text need not hold the whole value, and nothing says how to read it. A program reads such a field as a `str` and converts it. The fields are read in the struct's order. The text that the library's `csv_text` writes for a value gives that value back, but for STDCSV-8. An empty field is null for a nullable and the empty text for a `str`; for any other type it is no value. A default is not used: a line has every field. A struct with no field is read from the empty line, which `to_csv` writes for it, and any other line is `std.csv.field_count`.
- **STDCSV-12.** Proposed. `from_csv` gives a failure as an `err`, and never ends the run. The message gives the line, and for one field its name and its text.

  | Code | When |
  | --- | --- |
  | `std.csv.quote` | STDCSV-4 |
  | `std.csv.field_count` | The line has more or fewer fields than the struct. For a struct with no field, a line that is not empty |
  | `std.csv.field` | A field is no value of its type |

## Example

```hgl
module examples.fills

use std.csv::{csv_header, to_csv}

enum Side { buy, sell }

struct Fill {
    id: i64
    venue: str
    side: Side
    price: f64?
}

/** The line to record for a fill. */
export fn recorded(fill: atomic<Fill>) -> str => to_csv{separator: "|"}(fill)

test a_fill_is_one_line {
    let fill = Fill(id: 7, venue: "X", side: .sell, price: null)
    assert csv_header{separator: "|"}(fill) == "id|venue|side|price"
    assert eval recorded(fill: [fill]) == ["7|X|sell|"]
}
```
