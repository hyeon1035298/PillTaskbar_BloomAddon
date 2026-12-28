#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-only
#
# Checks that common/dew_shade.h still draws the shadows an earlier commit's drew, for an add-on
# that gives no form of its own: pixel by pixel, in memory, no window. With a folder for pictures
# it also writes the shadows of Bloom's two themes there.
# Usage: tools/check-shade.sh <commit> [<pictures folder>]     OUT_DIR (default build/shade)
set -euo pipefail

root="$(cd "$(dirname "$0")/.." && pwd)"
cxx="${CXX:-/c/Program Files/Windhawk/Compiler/bin/clang++.exe}"
out="${OUT_DIR:-$root/build/shade}"
if [[ $# -lt 1 ]]; then
    echo "usage: tools/check-shade.sh <commit> [<pictures folder>]" >&2
    exit 2
fi
mkdir -p "$out/before"
git -C "$root" show "$1:common/dew_shade.h" > "$out/before/dew_shade_before.h"
flags=(-target x86_64-w64-mingw32 -O2 -ffp-exception-behavior=maytrap -std=c++23 -static -Wall -Wextra -Wno-missing-field-initializers
       -DUNICODE -D_UNICODE -DWINVER=0x0A00 -D_WIN32_WINNT=0x0A00 -DNTDDI_VERSION=0x0A000008)
if [[ -n "${CPPWINRT_INCLUDE:-}" ]]; then flags+=(-isystem "$CPPWINRT_INCLUDE"); fi
"$cxx" "${flags[@]}" -DBEFORE_SHADE='"dew_shade_before.h"' -I"$out/before" -I"$root/common" \
    "$root/tools/shade-check.cpp" -o "$out/shade-check.exe" -lgdi32 -luser32 -lole32 -loleaut32 -lruntimeobject
if [[ $# -gt 1 ]]; then
    mkdir -p "$2"
    "$out/shade-check.exe" "$(cd "$2" && pwd -W 2>/dev/null || pwd)"
else
    "$out/shade-check.exe"
fi
