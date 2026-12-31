#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-only
# One bundle, one engine. No dependency on the runtime DLL or a running taskbar.
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
root="${PILL_ROOT:?missing PillTaskbar root}"
out="${OUT_DIR:?missing bundle directory}"
conf="${ADDON_CONF:?missing add-on configuration}"
cxx="${CXX:?missing compiler}"
addon="$(cd "$(dirname "$conf")" && pwd)"
# shellcheck disable=SC1090
source "$conf"
case "$ADDON_ID" in
    keep-awake) kind=COFFEE ;;
    brightness) kind=BRIGHTNESS ;;
    memory-clean) kind=MEMORY ;;
    *) echo "No standalone widget for $ADDON_ID" >&2; exit 2 ;;
esac

mod="$addon/$ADDON_MOD_SRC"
obj="$out/obj/widget"
mkdir -p "$obj"
python -I "$root/tools/make-schema.py" --defaults "$obj/settings_defaults.h" "$mod"
# Same compatibility floor and PerMonitorV2 manifest as the other XAML islands.
python -I "$root/own/manifest-res.py" "$root/own/PillPages.manifest" "$obj/widget.res"
flags=(-target x86_64-w64-mingw32 -std=c++23 -O2 -ffp-exception-behavior=maytrap -mguard=cf-nochecks
       -ffunction-sections -fdata-sections -DUNICODE -D_UNICODE -DWINVER=0x0A00 -D_WIN32_WINNT=0x0A00
       -D_WIN32_IE=0x0A00 -DNTDDI_VERSION=0x0A000008 -D__USE_MINGW_ANSI_STDIO=0
       -DBLOOM_WIDGET -DBLOOM_WIDGET_"$kind" -DWH_MOD_ID="L\"$ADDON_ID\""
       -DBLOOM_WIDGET_HOST="L\"${ADDON_NAME}Host.exe\"" -DBLOOM_WIDGET_SOURCE="\"$ADDON_MOD_SRC\""
       -I"$here" -I"$addon" -I"$root/runtime/include" -I"$root/common" -I"$root/own/src" -I"$obj")
if [[ -n "${CPPWINRT_INCLUDE:-}" ]]; then flags+=(-isystem "$CPPWINRT_INCLUDE"); fi
strip=(-s)
if [[ "${DEBUG:-0}" == 1 ]]; then strip=(-g); fi
read -ra libs <<<"$(sed -n 's#^// @compilerOptions *##p' "$mod")"
"$cxx" "${flags[@]}" "${strip[@]}" -municode -mwindows -static -Wl,--gc-sections \
    "$here/main.cpp" "$obj/widget.res" -o "$out/BloomWidget.exe" "${libs[@]}" -luser32 -ladvapi32
echo "built $out/BloomWidget.exe"
