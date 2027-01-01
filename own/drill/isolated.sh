#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-only
# Build only. No add-on host, runtime, symbols, live binaries or shell helper.
# OUT_DIR=<fresh build root> bash own/drill/isolated.sh
# offstage.exe <log> <build root>/drill-test/drill.exe <existing scratch folder> <suite> --no-launch
set -euo pipefail
if (( $# )); then
    echo 'Build only: set OUT_DIR and invoke without arguments. Run drill.exe through offstage.exe separately.' >&2
    exit 2
fi

here="$(cd "$(dirname "$0")" && pwd)"
root="$(cd "$here/../.." && pwd)"
src="$root/own/src"
cxx="${CXX:-/c/Program Files/Windhawk/Compiler/bin/clang++.exe}"
base="${OUT_DIR:-$root/build/own}"
out="$base/drill-test"
mkdir -p "$base"
# Never combine an old helper with a newly built driver or an installed bar.
mkdir "$out"
mkdir "$out/obj"
python -I "$root/tools/make-schema.py" --bar-defaults "$out/obj/bar_defaults.h" --easy "$root/addon/settings.easy.json" "$root/pill-taskbar.wh.cpp"
flags=(-target x86_64-w64-mingw32 -Os -std=c++23 -Wall -Wextra -Wno-missing-field-initializers
       -DUNICODE -D_UNICODE -DWINVER=0x0A00 -D_WIN32_WINNT=0x0A00 -DNTDDI_VERSION=0x0A000008
       -ffunction-sections -fdata-sections -I"$out/obj" -I"$root/common" -I"$root/host" -I"$src")
libs=(-static -Wl,--gc-sections -lshlwapi -luser32 -lgdi32 -lole32 -loleaut32 -lshell32 -lshcore
      -luuid -ldwmapi -lwinmm -lwindowscodecs)

# The mode reader and bar use protocol file names without a production identity.
cat > "$out/obj/addon_identity.h" <<'EOF'
#pragma once
#define ADDON_ID L"pill-drill"
#define ADDON_VERSION L"0"
#define ADDON_NAME L"PillDrill"
#define ADDON_TARGETS L"PillDrillChild.exe"
#define ADDON_WINDHAWK_MODS L""
#define ADDON_SYMBOL_MODULES
EOF

helper=(-DPILL_DRILL_CHILD -include "$here/isolation.h")
compile() {
    local source="$1" object="$2"
    shift 2
    "$cxx" "${flags[@]}" "${helper[@]}" "$@" -c "$source" -o "$out/obj/$object.o"
}
compile "$src/main.cpp" bar-entry -Dmain=DrillBarMain
compile "$root/own/guard/main.cpp" guard-entry -Dmain=DrillGuardMain
compile "$here/isolated.cpp" child
compile "$here/overflow_check.cpp" overflow-check
compile "$here/window_fill_check.cpp" window-fill-check
for unit in json util taskbar_mode standin autohide; do
    compile "$root/host/$unit.cpp" "host-$unit"
done
# An allowlist: fetch, windows_list, launcher, player, media, glass,
# access, OLE and system data are supplied by child.h instead.
for unit in app_input bar bar_monitors bar_pins bar_settings bar_view canvas edit_layout edit_parts edit_link folder_view folder_book folder_bridge folder_mail fullscreen local_group front guard held_icon island island_body island_line meter picture pill pill_place pill_reveal pill_layout pill_draw pill_input pins room settings \
            pages sheet song_cell tooltip tray_flyout usage window_place windows_bar words; do
    compile "$src/$unit.cpp" "$unit"
done
"$cxx" "${flags[@]}" "$out"/obj/*.o -o "$out/PillDrillChild.exe" "${libs[@]}"
# The synthetic tray client must pass the same image-name check as a widget.
cp "$out/PillDrillChild.exe" "$out/BloomWidget.exe"
# A local folder's edit actions require its owner to be the bar beside the page helper.
cp "$out/PillDrillChild.exe" "$out/PillBar.exe"
"$cxx" "${flags[@]}" "$here/isolated.cpp" "$out/obj/host-json.o" "$out/obj/host-util.o" -o "$out/drill.exe" "${libs[@]}" -limm32
"$cxx" "${flags[@]}" -municode "$here/pins_check.cpp" "$out/obj/pins.o" "$out/obj/host-json.o" \
    "$out/obj/host-util.o" -o "$out/verify-pins.exe" "${libs[@]}"
"$cxx" "${flags[@]}" "$here/folder_pins_check.cpp" "$out/obj/pins.o" "$out/obj/host-json.o" \
    "$out/obj/host-util.o" -o "$out/verify-folders.exe" "${libs[@]}"
"$cxx" "${flags[@]}" -municode "$here/fetch_check.cpp" "$src/process.cpp" "$out/obj/host-util.o" \
    -o "$out/verify-fetch.exe" "${libs[@]}"
"$cxx" "${flags[@]}" -municode "$here/local_group_check.cpp" "$out/obj/local_group.o" "$out/obj/canvas.o" \
    -o "$out/verify-local-group.exe" "${libs[@]}"
"$cxx" "${flags[@]}" -municode "$here/folder_mail_check.cpp" "$out/obj/folder_mail.o" \
    "$out/obj/host-json.o" "$out/obj/host-util.o" -o "$out/verify-folder-mail.exe" "${libs[@]}"
"$cxx" "${flags[@]}" -municode "$here/folder_book_check.cpp" \
    "$out"/obj/{folder_book,folder_view,folder_mail,local_group,canvas,pins,host-json,host-util}.o \
    -o "$out/verify-folder-book.exe" "${libs[@]}"
"$cxx" "${flags[@]}" "$here/beside_clock_check.cpp" -o "$out/verify-beside-clock.exe" "${libs[@]}" -ladvapi32
OUT_DIR="$out" bash "$root/own/build-pages.sh"
printf 'Built %s/drill.exe, PillDrillChild.exe, PillPages.exe and isolated checks (not run).\n' "$out"
