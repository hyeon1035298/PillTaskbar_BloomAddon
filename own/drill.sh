#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-only
# Runs drill.exe with a folder of its own. It must be started on a desktop without a taskbar (the drill refuses otherwise).
# Usage: own/drill.sh <pictures folder> [idle seconds] [arguments for PillBar.exe]
here="$(cd "$(dirname "$0")" && pwd)"
out="${OUT_DIR:-$(dirname "$here")/build/own}"
mkdir -p "$1"
if [[ -f "$out/PillPages.exe" ]]; then cp "$out/PillPages.exe" "$out/drill/"; fi
"$out/drill/drill.exe" "$(cygpath -m "$1")" "${2:-20}" "${@:3}"
