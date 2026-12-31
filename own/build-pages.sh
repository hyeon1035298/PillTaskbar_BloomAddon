#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-only
#
# Builds PillPages.exe (own/pages/main.cpp) from the add-on's own source, as tools/build-panel-host.sh builds the program
# that draws its pages for pictures.
# Usage: own/build-pages.sh   (OUT_DIR, default build/own)
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
root="$(dirname "$here")"
cxx="${CXX:-/c/Program Files/Windhawk/Compiler/bin/clang++.exe}"
out="${OUT_DIR:-$root/build/own}"
mkdir -p "$out/gen"
mod="$root/pill-taskbar.wh.cpp"
windows() { if command -v cygpath > /dev/null; then cygpath -m "$1"; else echo "$1"; fi; }
python -I "$root/tools/make-schema.py" --defaults "$out/gen/settings_defaults.h" "$mod"
python -I "$root/tools/make-words.py" --out "$out/gen/pill_words.h" "$mod" "$root/lang"
cat > "$out/gen/pages.cpp" <<EOF2
#include "$(windows "$mod")"
#include "settings_defaults.h"
namespace pages {
const PillAddonDefault* Defaults(size_t& count) {
    count = std::size(kSettingDefaults);
    return kSettingDefaults;
}
}  // namespace pages
#include "$(windows "$here/pages/main.cpp")"
EOF2
flags=(-target x86_64-w64-mingw32 -ffp-exception-behavior=maytrap -std=c++23 -DUNICODE -D_UNICODE -DWINVER=0x0A00
       -D_WIN32_WINNT=0x0A00 -D_WIN32_IE=0x0A00 -DNTDDI_VERSION=0x0A000008 -D__USE_MINGW_ANSI_STDIO=0 -DPILL_RUNTIME_BUILD
       -Wno-everything -I"$root/runtime/include" -I"$root/common" -I"$root/tools" -I"$out/gen" -I"$here/pages")
if [[ -n "${CPPWINRT_INCLUDE:-}" ]]; then flags+=(-isystem "$CPPWINRT_INCLUDE"); fi
"$cxx" "${flags[@]}" ${OPTIMISE:--O1} -DWH_MOD -DWH_MOD_ID='L"pill-taskbar"' -DWH_MOD_VERSION='L"0"' \
    -include "$root/runtime/include/windhawk_api.h" -c "$out/gen/pages.cpp" -o "$out/gen/pages.o" &
unit=$!
for f in "$here/pages/runtime.cpp" "$here/pages/values.cpp" "$here/src/folder_mail.cpp" "$here/src/windows_list.cpp" "$here/src/windows_bar.cpp" "$root/host/json.cpp" "$root/host/util.cpp"; do
    "$cxx" "${flags[@]}" -Os -c "$f" -o "$out/gen/$(basename "$f" .cpp).o"
done
wait "$unit"
python -I "$here/manifest-res.py" "$here/PillPages.manifest" "$out/PillPages.res"
libs=$(sed -n 's#^// @compilerOptions *##p' "$mod")
# shellcheck disable=SC2086
"$cxx" -target x86_64-w64-mingw32 -static -s -mwindows -Wl,--gc-sections "$out/gen/"{pages,runtime,values,folder_mail,windows_list,windows_bar,json,util}.o \
    "$out/PillPages.res" -o "$out/PillPages.exe" $libs -lole32 -loleaut32 -lruntimeobject -lshell32 -luuid -luser32 -lgdi32 -lwindowscodecs -ldwmapi
ls -l "$out/PillPages.exe"
