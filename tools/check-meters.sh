#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-only
#
# Checks where the ink of the own taskbar's usage meters stands: every shape, both styles, a bar along the screen and
# one at its side, 100 to 250 %. In memory, no window. With .svg files it takes those marks too and writes pictures.
# Usage: tools/check-meters.sh [<svg>...]     OUT_DIR (default build/meters)
set -euo pipefail

root="$(cd "$(dirname "$0")/.." && (pwd -W 2>/dev/null || pwd))"
cxx="${CXX:-/c/Program Files/Windhawk/Compiler/bin/clang++.exe}"
out="${OUT_DIR:-$root/build/meters}"
mkdir -p "$out"
python -I "$root/tools/make-schema.py" --bar-defaults "$out/bar_defaults.h" --easy "$root/addon/settings.easy.json" "$root/pill-taskbar.wh.cpp"
flags=(-target x86_64-w64-mingw32 -O2 -std=c++23 -municode -static -Wall -Wextra -Wno-missing-field-initializers
       -DUNICODE -D_UNICODE -DWINVER=0x0A00 -D_WIN32_WINNT=0x0A00 -DNTDDI_VERSION=0x0A000008)
"$cxx" "${flags[@]}" -I"$out" -I"$root/common" -I"$root/own/src" "$root/tools/meter-check.cpp" \
    "$root"/own/src/{meter,canvas,svg}.cpp -o "$out/meter-check.exe" \
    -lshlwapi -luser32 -lgdi32 -lole32 -luuid -lwindowscodecs
"$out/meter-check.exe" "$(cd "$out" && (pwd -W 2>/dev/null || pwd))" "$@"
