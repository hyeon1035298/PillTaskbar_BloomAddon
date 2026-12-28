#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-only
#
# Builds tools/look-check.cpp, the checks of the looks in common/bloom_look.h, and runs it with the
# arguments given (none: the checks; --dump: every value as JSON). No window, no explorer, no network.
# OUT_DIR (default build/look-check).
set -euo pipefail

root="$(cd "$(dirname "$0")/.." && pwd)"
cxx="${CXX:-/c/Program Files/Windhawk/Compiler/bin/clang++.exe}"
out="${OUT_DIR:-$root/build/look-check}"
mkdir -p "$out"

defs=(-DUNICODE -D_UNICODE -DNOMINMAX -DWINVER=0x0A00 -D_WIN32_WINNT=0x0A00 -D_WIN32_IE=0x0A00
      -DNTDDI_VERSION=0x0A000008)
"$cxx" -target x86_64-w64-mingw32 -O2 "${defs[@]}" -std=c++23 -Wall -Wextra -static -s -I"$root/common" \
    "$root/tools/look-check.cpp" -o "$out/look-check.exe" -lshell32 -lole32 -luuid
"$out/look-check.exe" "$@"
