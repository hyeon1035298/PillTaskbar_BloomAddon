# SPDX-License-Identifier: GPL-3.0-only
"""Stops new copies of Bloom's accent colours in add-on code: they come from common/bloom_accent.h.

    python tools/check-accent.py [<file>...]        files staged for commit (default: every staged C++ file)

The colours are the presets in this checkout's common/bloom_accent.h (Gray left out: it is a neutral too). A file
fails only when the commit raises the number of those literals in it (0xAARRGGBB, 0xRRGGBB or #RRGGBB), so code that
already has them passes until it is cleaned up. A line that must keep one carries `accent-ok: <reason>`.
Run from the repository being committed; exit 1 lists each new literal with the fix.
"""
import re
import subprocess
import sys
from pathlib import Path

HEADER = Path(__file__).resolve().parent.parent / "common" / "bloom_accent.h"
CODE = (".cpp", ".h", ".hpp", ".c")


def accent_rgbs():
    text = HEADER.read_text(encoding="utf-8")
    rows = re.findall(r'\{L"(\w+)", \{0x[0-9A-F]{2}([0-9A-F]{6}), 0x[0-9A-F]{2}([0-9A-F]{6})\}\}', text)
    return {rgb for key, dark, light in rows if key != "gray" for rgb in (dark, light)}


def literal_re(rgbs):
    alt = "|".join(sorted(rgbs))
    return re.compile(rf"(?:0x(?:[0-9A-Fa-f]{{2}})?|#)({alt})\b", re.IGNORECASE)


def git(*args):
    r = subprocess.run(["git", *args], capture_output=True, text=True, encoding="utf-8", errors="replace")
    return r.stdout if r.returncode == 0 else None


def count(text, pat):
    return sum(len(pat.findall(line)) for line in text.splitlines() if "accent-ok:" not in line)


def main(files):
    if not files:
        files = (git("diff", "--cached", "--name-only", "--diff-filter=ACM") or "").split()
    pat = literal_re(accent_rgbs())
    bad = []
    for f in files:
        if not f.endswith(CODE) or Path(f).name == HEADER.name:
            continue
        staged = git("show", f":{f}") or ""
        before = git("show", f"HEAD:{f}") or ""
        if count(staged, pat) > count(before, pat):
            old = {line.strip() for line in before.splitlines()}
            for n, line in enumerate(staged.splitlines(), 1):
                if pat.search(line) and "accent-ok:" not in line and line.strip() not in old:
                    bad.append(f"{f}:{n}: {line.strip()[:120]}")
    if bad:
        print("check-accent: new copies of Bloom's accent colours:")
        print("\n".join("  " + b for b in bad))
        print("Use bloom::kDefaultAccent or bloom::ResolveAccent from bloom_accent.h (PillTaskbar common/) instead.")
        print("A line that must keep the literal takes `accent-ok: <reason>`.")
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
