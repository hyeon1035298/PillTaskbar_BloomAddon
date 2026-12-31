#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-only
# Build only. The shell, the registry, apps and keyboard state are test doubles.
# On a private desktop: use the generated fixture for LOCALAPPDATA, APPDATA, USERPROFILE and check.exe's argument.
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
root="$(cd "$here/../.." && pwd)"
src="$root/own/src"
out="$OUT_DIR/start-check"
mkdir -p "$out"
python -I "$root/tools/make-schema.py" --bar-defaults "$out/bar_defaults.h" --easy "$root/addon/settings.easy.json" "$root/pill-taskbar.wh.cpp"
cxx="${CXX:-/c/Program Files/Windhawk/Compiler/bin/clang++.exe}"
flags=(-target x86_64-w64-mingw32 -Os -std=c++23 -Wall -Wextra -Werror -Wno-missing-field-initializers
       -DUNICODE -D_UNICODE -DWINVER=0x0A00 -D_WIN32_WINNT=0x0A00 -DNTDDI_VERSION=0x0A000008
       -ffunction-sections -fdata-sections -I"$out" -I"$root/common" -I"$root/host" -I"$src" -DPILL_DRILL_CHILD
       -DPILL_START_CHECK -include "$here/start_fixture.h")
objects=()
for source in "$root/host/json.cpp" "$root/host/util.cpp" "$src"/{app_input,canvas,edit_layout,edit_parts,edit_link,folder_view,front,fullscreen,guard,held_icon,island,island_body,island_line,local_group,meter,pages,picture,pill,pill_draw,pill_input,pill_layout,pill_place,pill_reveal,pins,room,sheet,song_cell,tooltip,tray_flyout,usage,window_place,windows_bar,words}.cpp "$here/start_check.cpp"; do
    obj="$out/$(basename "$source" .cpp).o"
    echo "$(basename "$source")"
    "$cxx" "${flags[@]}" -c "$source" -o "$obj"
    objects+=("$obj")
done
"$cxx" -target x86_64-w64-mingw32 -municode "${objects[@]}" -static -Wl,--gc-sections -o "$OUT_DIR/check.exe" \
    -lshlwapi -luser32 -lgdi32 -lole32 -loleaut32 -lshell32 -lshcore -luuid -ldwmapi -lwinmm -lwindowscodecs \
    -lruntimeobject -ladvapi32 -lpropsys -lpsapi
fixture="$out/fixture"
if [[ ! -e "$fixture" ]]; then
    mkdir "$fixture"
    for name in hidden shown numeric missing; do
        mkdir "$fixture/$name"
        case "$name" in
            hidden) search=',"search.hidden":true' ;;
            shown) search=',"search.hidden":false' ;;
            numeric) search=',"search.hidden":1' ;;
            missing) search='' ;;
        esac
        printf '{"pill.theme":"dark","pill.glass":false,"island.enabled":false,"folders.enabled":false%s}\n' \
            "$search" > "$fixture/$name/values.json"
        printf '{"language":"en"}\n' > "$fixture/$name/settings.json"
    done
fi
