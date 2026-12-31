#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-only
#
# Builds the own taskbar and its drill with the compiler Windhawk ships (CXX picks another llvm-mingw):
#   PillBar.exe    the taskbar, and its app reader, which is the same program started for a moment
#   PillGuard.exe  the second process (guard/main.cpp)
#   PillPages.exe  the pages over the pill, from the add-on's own source (own/build-pages.sh)
#   drill/drill.exe  plays Windows' taskbar and an app, and measures (drill/drill.cpp)
# Usage: own/build.sh   (OUT_DIR, default build/own)
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
root="$(dirname "$here")"
export cxx="${CXX:-/c/Program Files/Windhawk/Compiler/bin/clang++.exe}"
out="${OUT_DIR:-$root/build/own}"
export objects="$out/obj"
mkdir -p "$objects"
if [[ ! -f "$objects/addon_identity.h" || "$root/addon/addon.conf" -nt "$objects/addon_identity.h" ||
      "$root/tools/make-identity.py" -nt "$objects/addon_identity.h" ]]; then
    python -I "$root/tools/make-identity.py" "$root/addon/addon.conf" "$objects"
fi
defaults="$objects/bar_defaults.h"
if [[ ! -f "$defaults" || "$root/tools/make-schema.py" -nt "$defaults" ||
      "$root/pill-taskbar.wh.cpp" -nt "$defaults" || "$root/addon/settings.easy.json" -nt "$defaults" ]]; then
    python -I "$root/tools/make-schema.py" --bar-defaults "$defaults" --easy "$root/addon/settings.easy.json" "$root/pill-taskbar.wh.cpp"
fi
flags=(-target x86_64-w64-mingw32 -Os -std=c++23 -Wall -Wextra -Wno-missing-field-initializers -DUNICODE -D_UNICODE
       -DWINVER=0x0A00 -D_WIN32_WINNT=0x0A00 -DNTDDI_VERSION=0x0A000008 -ffunction-sections -fdata-sections
       -I"$objects" -I"$root/common" -I"$here/src")
if [[ -n "${CPPWINRT_INCLUDE:-}" ]]; then flags+=(-isystem "$CPPWINRT_INCLUDE"); fi
libs=(-lshlwapi -luser32 -lgdi32 -lole32 -loleaut32 -lshell32 -lshcore -luuid -ldwmapi -ladvapi32 -lpsapi -lpropsys -lruntimeobject
      -lcoremessaging -lwinmm -lwindowscodecs)

compile() {
    local object="$objects/$(basename "$(dirname "$1")")-$(basename "$1" .cpp).o"
    # Any header may be in any of them, so a newer header makes all of them anew.
    if [[ -f "$object" && "$object" -nt "$1" && "$object" -nt "$objects/headers" ]]; then return; fi
    "$cxx" "${@:2}" -c "$1" -o "$object"
}
export -f compile
newest="$(ls -t "$here"/src/*.h "$root"/common/*.h "$root"/host/json.h "$objects/addon_identity.h" "$defaults" "$here/build.sh" | head -1)"
if [[ ! -f "$objects/headers" || "$newest" -nt "$objects/headers" ]]; then touch "$objects/headers"; sleep 1; fi
sources=("$here"/src/*.cpp "$root/host/json.cpp" "$root/host/util.cpp" "$here"/guard/main.cpp "$here"/drill/drill.cpp)
printf '%s\0' "${sources[@]}" | xargs -0 -P 4 -I{} bash -c 'compile "$@"' _ {} "${flags[@]}"

link() {
    "$cxx" -target x86_64-w64-mingw32 -s -static -Wl,--gc-sections "${@:2}" -o "$out/$1" "${libs[@]}"
}
some() { printf "$objects/src-%s.o\n" "$@"; }
python -I "$here/manifest-res.py" "$here/PillBar.manifest" "$out/PillBar.res"
link PillBar.exe -mwindows "$objects"/src-*.o "$objects/host-json.o" "$objects/host-util.o" "$out/PillBar.res"
mapfile -t shared < <(some windows_bar sheet glass compositor picture canvas process)
link PillGuard.exe -mwindows "$objects/guard-main.o" "${shared[@]}" "$out/PillBar.res"
# Only the private drill copies may accept a substitute shell and stall for the guard.
mkdir -p "$out/drill"
for unit in windows_bar bar; do
    "$cxx" "${flags[@]}" '-DDRILL_SHELL=L"drill.exe"' -c "$here/src/$unit.cpp" -o "$objects/drill-$unit.o"
done
bar=("$objects"/src-*.o)
bar=("${bar[@]/%src-windows_bar.o/drill-windows_bar.o}")
link drill/PillBar.exe -mwindows "${bar[@]/%src-bar.o/drill-bar.o}" "$objects/host-json.o" "$objects/host-util.o" "$out/PillBar.res"
link drill/PillGuard.exe -mwindows "$objects/guard-main.o" "${shared[@]/%src-windows_bar.o/drill-windows_bar.o}" "$out/PillBar.res"
link drill/drill.exe "$objects/drill-drill.o" "$objects/drill-windows_bar.o"
ls -l "$out"/*.exe
