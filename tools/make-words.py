# SPDX-License-Identifier: GPL-3.0-only
"""Makes the Japanese and Chinese table of a mod's words, and checks that nothing in it is missing.

    python tools/make-words.py <mod source> <folder of ja.tsv and zh.tsv> [--out <pill_words.h>]

The mod writes a text as Tr(L"한국어", L"English"), or Words(L"한국어", L"English") where it is kept, both next to each
other. The other two languages come from ja.tsv and zh.tsv, one line each: the English text, a tab, the translation.
{0}, {1} are holes filled in after. Exits 1, naming each text, when a translation is missing or no text uses it any
more, when the holes of a text's languages differ, or when one English text stands for two Korean ones with different
holes. Without --out nothing is written.
"""
import argparse
import re
import sys
from pathlib import Path

LITERAL = r'L"(?:[^"\\]|\\.)*"'
LITERALS = rf"{LITERAL}(?:\s*{LITERAL})*"
PAIR = re.compile(rf"\b(?:Tr|Words)\(\s*({LITERALS})\s*,\s*({LITERALS})\s*[,)]")
CALL = re.compile(r"\b(?:Tr|Words)\(\s*L\"")
HOLE = re.compile(r"\{\d\}")
LANGUAGES = ("ja", "zh")


def text_of(literals):
    return "".join(m[2:-1] for m in re.findall(LITERAL, literals))


def holes(text):
    return sorted(HOLE.findall(text))


def read_table(path):
    rows, problems = {}, []
    for number, line in enumerate(path.read_text(encoding="utf-8").splitlines(), 1):
        if not line:
            continue
        parts = line.split("\t")
        if len(parts) != 2 or not all(parts):
            problems.append(f"{path.name}:{number}: not an English text, a tab and a translation")
        elif parts[0] in rows:
            problems.append(f"{path.name}:{number}: {parts[0]!r} is there twice")
        else:
            rows[parts[0]] = parts[1]
    return rows, problems


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("source", type=Path)
    ap.add_argument("tables", type=Path)
    ap.add_argument("--out", type=Path)
    a = ap.parse_args()
    source = a.source.read_text(encoding="utf-8")
    # PillPages supplies its own menu entries in addition to the shared page builders.
    pages = a.source.parent / "own" / "pages" / "main.cpp"
    if pages.is_file():
        source += "\n" + pages.read_text(encoding="utf-8")
    problems, used = [], {}
    pairs = list(PAIR.finditer(source))
    if len(pairs) != len(CALL.findall(source)):
        starts = {m.start() for m in pairs}
        for m in CALL.finditer(source):
            if m.start() not in starts:
                problems.append(f"line {source.count(chr(10), 0, m.start()) + 1}: not two texts side by side")
    for m in pairs:
        korean, english = text_of(m[1]), text_of(m[2])
        line = source.count("\n", 0, m.start()) + 1
        if holes(korean) != holes(english):
            problems.append(f"line {line}: {english!r} has other holes than {korean!r}")
        used.setdefault(english, line)
    tables = {}
    for language in LANGUAGES:
        rows, found = read_table(a.tables / f"{language}.tsv")
        problems += found
        for english, line in used.items():
            if english not in rows:
                problems.append(f"{language}.tsv: {english!r} (line {line} of {a.source.name}) is missing")
            elif holes(rows[english]) != holes(english):
                problems.append(f"{language}.tsv: {english!r} has other holes than its translation")
        problems += [f"{language}.tsv: {english!r} is not used any more" for english in rows if english not in used]
        tables[language] = rows
    if problems:
        print("\n".join("make-words: " + p for p in problems))
        return 1
    if a.out:
        # sorted as wide characters compare, for the search in the mod
        order = sorted(used, key=lambda t: t.encode("utf-16-be"))
        body = "\n".join(f'    {{L"{t}", L"{tables["ja"][t]}", L"{tables["zh"][t]}"}},' for t in order)
        a.out.write_text(
            "// Made by tools/make-words.py from the mod's texts, ja.tsv and zh.tsv: do not edit.\n#pragma once\n\n"
            "struct WordRow {\n    const wchar_t *english, *japanese, *chinese;\n};\n\n"
            f"inline constexpr WordRow kWords[] = {{\n{body}\n}};\n",
            encoding="utf-8", newline="\n")
    print(f"make-words: {len(used)} texts in {len(LANGUAGES) + 2} languages")
    return 0


if __name__ == "__main__":
    sys.exit(main())
