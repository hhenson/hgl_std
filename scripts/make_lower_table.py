#!/usr/bin/env python3
"""Write native/hgraph/std/lower_table.hpp, the table of std.text::lower (STDTEXT-19).

Usage, from the repository's top:

    python3 scripts/make_lower_table.py DIR > native/hgraph/std/lower_table.hpp

DIR holds UnicodeData.txt, SpecialCasing.txt and DerivedCoreProperties.txt of one
version of Unicode, from https://www.unicode.org/Public/VERSION/ucd/. They are not
committed. The same files give the same bytes. For another version, change VERSION
here and in spec/text.md.
"""

import hashlib
import pathlib
import sys

VERSION = "18.0.0"
SIGMA = 0x03A3
FILES = ("UnicodeData.txt", "SpecialCasing.txt", "DerivedCoreProperties.txt")


def records(text):
    """The fields of each line that has any, its comment removed."""
    for line in text.splitlines():
        line = line.split("#", 1)[0].strip()
        if line:
            yield [field.strip() for field in line.split(";")]


def code_points(field):
    return tuple(int(value, 16) for value in field.split())


def simple_mappings(text):
    """What UnicodeData.txt gives each character with a lower case of its own."""
    return {int(row[0], 16): int(row[13], 16) for row in records(text) if row[13]}


def special_mappings(text, simple):
    """The mappings of SpecialCasing.txt that hold everywhere and are not simple."""
    special = {}
    for code, lower, _title, _upper, *rest in records(text):
        source, target = int(code, 16), code_points(lower)
        condition = rest[0].split() if rest else []
        if not condition:
            if target != (simple.get(source, source),):
                special[source] = target
        elif condition == ["Final_Sigma"]:
            if (source, target) != (SIGMA, (0x03C2,)):
                sys.exit(f"text.cpp does not know this Final_Sigma mapping: {code}")
        elif not (condition[0].islower() and len(condition[0]) == 2):
            # A language's mapping starts with its two-letter tag, and is not used.
            sys.exit(f"text.cpp does not know the condition {rest[0]!r} of {code}")
    return special


def property_ranges(text, name):
    """The ranges of characters that have a property, joined where they touch."""
    found = []
    for row in records(text):
        if row[1] == name and len(row) == 2:
            first, _, last = row[0].partition("..")
            found.append((int(first, 16), int(last or first, 16)))
    joined = []
    for first, last in sorted(found):
        if joined and first == joined[-1][1] + 1:
            joined[-1][1] = last
        else:
            joined.append([first, last])
    return joined


def mapping_runs(simple):
    """Runs (first, last, step, offset) of characters whose lower case is `offset` on.

    A run's characters are next to each other, or every second one.
    """
    runs = []
    for source, target in sorted(simple.items()):
        offset = target - source
        if runs and runs[-1][3] == offset:
            first, last, step, _ = runs[-1]
            gap = source - last
            if gap == step or (first == last and gap in (1, 2)):
                runs[-1] = (first, source, gap, offset)
                continue
        runs.append((source, source, 1, offset))
    return runs


def array(kind, name, rows):
    return [f"inline constexpr {kind} {name}[] = {{", *(f"    {{{row}}}," for row in rows), "};"]


def main():
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    data = {name: (pathlib.Path(sys.argv[1]) / name).read_bytes() for name in FILES}
    text = {name: content.decode("utf-8") for name, content in data.items()}
    for name in FILES[1:]:  # UnicodeData.txt does not say its version.
        first = text[name].partition("\n")[0].strip()
        if first != f"# {name.removesuffix('.txt')}-{VERSION}.txt":
            sys.exit(f"{name} is not of Unicode {VERSION}: {first}")

    simple = simple_mappings(text["UnicodeData.txt"])
    special = special_mappings(text["SpecialCasing.txt"], simple)
    runs = mapping_runs({source: to for source, to in simple.items() if source not in special})
    ranges = {
        name: property_ranges(text["DerivedCoreProperties.txt"], name)
        for name in ("Cased", "Case_Ignorable")
    }

    lines = [
        f"// Written by scripts/make_lower_table.py from Unicode {VERSION}. Do not edit.",
        "// Unicode's data is (c) Unicode, Inc., under https://www.unicode.org/license.txt.",
        "// SHA-256 of the files read:",
        *(f"//   {hashlib.sha256(data[name]).hexdigest()}  {name}" for name in FILES),
        "#pragma once",
        "",
        "#include <cstdint>",
        "#include <string_view>",
        "",
        "namespace hgl_std::lower_table",
        "{",
        "// The characters `first`, `first + step`, ... `last` have their lower case `offset` on.",
        "struct Run",
        "{",
        "    char32_t first;",
        "    char32_t last;",
        "    char32_t step;",
        "    std::int32_t offset;",
        "};",
        "",
        "// A character whose lower case is several.",
        "struct Special",
        "{",
        "    char32_t from;",
        "    std::u32string_view to;",
        "};",
        "",
        "struct Range",
        "{",
        "    char32_t first;",
        "    char32_t last;",
        "};",
        "",
        "// Each array is in the order of its characters.",
        *array("Run", "runs", (f"0x{a:04X}, 0x{b:04X}, {s}, {o}" for a, b, s, o in runs)),
        "",
        *array(
            "Special",
            "specials",
            (
                f'0x{source:04X}, U"' + "".join(f"\\U{c:08X}" for c in target) + '"'
                for source, target in sorted(special.items())
            ),
        ),
        "",
        "// Unicode's property Cased.",
        *array("Range", "cased", (f"0x{a:04X}, 0x{b:04X}" for a, b in ranges["Cased"])),
        "",
        "// Unicode's property Case_Ignorable.",
        *array("Range", "case_ignorable", (f"0x{a:04X}, 0x{b:04X}" for a, b in ranges["Case_Ignorable"])),
        "}",
    ]
    sys.stdout.write("\n".join(lines) + "\n")


if __name__ == "__main__":
    main()
