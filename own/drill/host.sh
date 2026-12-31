#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-only
# The add-on's host with the own taskbar as its stand-in, on the drill's desktop. The host takes the drill for explorer
# (DRILL_SHELL) and is built under a name of its own, so its mutex, events, window and data folder are not those of an
# installed one, and beside a runtime that is an empty file, so nothing could be loaded anywhere. It gets no symbols,
# which is the end the stand-in is for.
# Usage: own/drill/host.sh <pictures folder>   (own/build.sh first; OUT_DIR as there)
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
root="$(dirname "$(dirname "$here")")"
out="${OUT_DIR:-$root/build/own}/drill"
made="$out/host"
mkdir -p "$made" "$1"
sed -e 's/^ADDON_ID=.*/ADDON_ID="stand-in-drill"/' -e 's/^ADDON_NAME=.*/ADDON_NAME="StandInDrill"/' \
    -e 's/^ADDON_WINDHAWK_MODS=.*/ADDON_WINDHAWK_MODS="local@stand-in-drill"/' -e 's/^ADDON_STAND_IN=.*/ADDON_STAND_IN="0"/' "$root/addon/addon.conf" > "$made/addon.conf"
host="$made/StandInDrillHost.exe"
if [[ ! -f "$host" || -n "$(find "$root/host" "$root/common" -type f \( -name '*.cpp' -o -name '*.h' \) \
    -newer "$host" -print -quit)" ]]; then
    HOST_DEFS='-DDRILL_SHELL=L"drill.exe"' ADDON_CONF="$made/addon.conf" OUT_DIR="$made" bash "$root/tools/build-addon.sh" host
fi
cp "$host" "$out/"
: > "$out/StandInDrillRuntime.dll"
python -I "$root/tools/symbol-list.py" "$root/pill-taskbar.wh.cpp" "$out/symbols.txt" "$out/symbols-meta.txt"
"$out/drill.exe" "$(cygpath -m "$1")" host
