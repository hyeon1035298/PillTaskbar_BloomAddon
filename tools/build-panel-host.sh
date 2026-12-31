#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-only
#
# Builds panel-host.exe, which draws an add-on's XAML pages outside explorer and saves them as
# pictures (panel-host.cpp says how and with which options). The mod's source is compiled as it
# is, with the add-on's scenes file after it in the same unit (panel-host.h).
# Usage: tools/build-panel-host.sh <mod source> <scenes source> <out folder>
# Then:  <out folder>/panel-host.exe <pictures folder> [options]
set -euo pipefail

if [[ $# -ne 3 ]]; then
    echo "usage: tools/build-panel-host.sh <mod source> <scenes source> <out folder>" >&2
    exit 2
fi
root="$(cd "$(dirname "$0")/.." && pwd)"
cxx="${CXX:-/c/Program Files/Windhawk/Compiler/bin/clang++.exe}"
mod="$(cd "$(dirname "$1")" && pwd)/$(basename "$1")"
scenes="$(cd "$(dirname "$2")" && pwd)/$(basename "$2")"
mkdir -p "$3/gen"
out="$(cd "$3" && pwd)"

# Paths inside a C++ source are Windows'.
if command -v cygpath > /dev/null; then
    mod_name="$(cygpath -m "$mod")" scenes_name="$(cygpath -m "$scenes")"
else
    mod_name="$mod" scenes_name="$scenes"
fi
python -I "$root/tools/make-schema.py" --defaults "$out/gen/settings_defaults.h" "$mod"
# A mod whose Japanese and Chinese words are in a lang folder beside it.
if [[ -d "$(dirname "$mod")/lang" ]]; then
    python -I "$root/tools/make-words.py" --out "$out/gen/pill_words.h" "$mod" "$(dirname "$mod")/lang"
fi
cat > "$out/gen/panel-mod.cpp" <<EOF2
#include "$mod_name"
#include "panel-host.h"
#include "settings_defaults.h"
namespace panel {
const PillAddonDefault* Defaults(size_t& count) {
    count = std::size(kSettingDefaults);
    return kSettingDefaults;
}
}  // namespace panel
#include "$scenes_name"
EOF2

# The flags tools/build-addon.sh gives a mod, but not optimised: pages are built once a picture.
flags=(-target x86_64-w64-mingw32 -ffp-exception-behavior=maytrap -std=c++23 -DUNICODE -D_UNICODE
       -DWINVER=0x0A00 -D_WIN32_WINNT=0x0A00 -D_WIN32_IE=0x0A00 -DNTDDI_VERSION=0x0A000008 -D__USE_MINGW_ANSI_STDIO=0
       -DPILL_RUNTIME_BUILD -I"$root/runtime/include" -I"$root/common" -I"$root/tools" -I"$out/gen")
if [[ -n "${CPPWINRT_INCLUDE:-}" ]]; then flags+=(-isystem "$CPPWINRT_INCLUDE"); fi

# The host itself is the same for every mod: compiled again only when its files changed.
host=0
for f in tools/panel-host.cpp tools/panel-host.h common/dew_shade.h runtime/include/pill_runtime_api.h; do
    if [[ ! -f "$out/panel-host.o" || "$root/$f" -nt "$out/panel-host.o" ]]; then host=1; fi
done
if [[ $host == 1 ]]; then
    "$cxx" "${flags[@]}" -O1 -Wall -Wextra -Wno-missing-field-initializers -municode \
        -c "$root/tools/panel-host.cpp" -o "$out/panel-host.o" &
    host_job=$!
fi
"$cxx" "${flags[@]}" -DWH_MOD -DWH_MOD_ID='L"panel-host"' -DWH_MOD_VERSION='L"0"' \
    -include "$root/runtime/include/windhawk_api.h" -c "$out/gen/panel-mod.cpp" -o "$out/panel-mod.o"
if [[ $host == 1 ]]; then wait "$host_job" || { rm -f "$out/panel-host.o"; exit 1; }; fi
libs=$(sed -n 's#^// @compilerOptions *##p' "$mod")
# shellcheck disable=SC2086
"$cxx" -target x86_64-w64-mingw32 -static -municode "$out/panel-host.o" "$out/panel-mod.o" -o "$out/panel-host.exe" \
    $libs -lole32 -loleaut32 -lruntimeobject -lshell32 -luuid -luser32 -lgdi32 -lwindowscodecs
# Windows makes no XAML island for a program that names no version it was tested with. The version
# also picks XAML's rules for font weights: with this one they are explorer's, with 10.0.18362.0
# Malgun Gothic at 600 comes out heavier than there.
cat > "$out/panel-host.exe.manifest" <<'EOF2'
<?xml version="1.0" encoding="UTF-8" standalone="yes"?>
<assembly xmlns="urn:schemas-microsoft-com:asm.v1" manifestVersion="1.0">
  <compatibility xmlns="urn:schemas-microsoft-com:compatibility.v1">
    <application>
      <supportedOS Id="{8e0f7a12-bfb3-4fe8-b9a5-48fd50a15a9a}"/>
      <maxversiontested Id="10.0.22621.0"/>
    </application>
  </compatibility>
</assembly>
EOF2
echo "built $3/panel-host.exe"
