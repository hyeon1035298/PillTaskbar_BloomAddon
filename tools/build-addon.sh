#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-only
#
# Builds a Bloom add-on with the compiler Windhawk ships and Windhawk's mod flags. The
# add-on's names come from its addon.conf (ADDON_CONF, default addon/addon.conf, the
# PillTaskbar one); <name> below is its ADDON_NAME:
#   <name>Runtime.dll  the Windhawk API subset, MinHook, and Zydis for an add-on whose
#                      mod calls Wh_Disasm (ADDON_DISASM=1 in its conf)
#   <name>.dll         the mod source unchanged, plus addon/addon_entry.cpp
#   <name>Host.exe     symbols (and porting them when a PDB is not published), injection,
#                      explorer watch
#   PillBar.exe, PillGuard.exe, PillPages.exe  the taskbar of own/, the host's stand-in
#                      (ADDON_STAND_IN=1 in the conf)
#   symbols.txt, symbols-meta.txt (which names are required), port-sources.txt (the
#   tools/port-sources.txt lines of ADDON_SYMBOL_MODULES), addon.json, THIRD_PARTY.md
#   (and settings.schema.json with ADDON_SCHEMA=1,
#   with the mod's file-kept items too with ADDON_FILE_SETTINGS=1, both set in the conf)
#   BloomWidget.exe    the notification-area controls of a standalone add-on
# Usage: tools/build-addon.sh [all|runtime|mod|host|own|widget|bundle]...  (default all)
# OUT_DIR (default build/addon), MOD_SRC (default the conf's), DEBUG=1 keeps symbols in the binaries.
set -euo pipefail

root="$(cd "$(dirname "$0")/.." && pwd)"
cxx="${CXX:-/c/Program Files/Windhawk/Compiler/bin/clang++.exe}"
out="${OUT_DIR:-$root/build/addon}"
obj="$out/obj"
gen="$out/gen"
mkdir -p "$out" "$obj" "$gen"

conf="${ADDON_CONF:-$root/addon/addon.conf}"
conf_dir="$(cd "$(dirname "$conf")" && pwd)"
python -I "$root/tools/make-identity.py" "$conf" "$gen"
# A key a conf may leave out that decides what is built, with the value it then gets
# (make-identity.py's DEFAULTS); set here so nothing in the environment stands in.
ADDON_DISASM=0
ADDON_STAND_IN=0
# shellcheck disable=SC1090
source "$conf"
name="$ADDON_NAME"
mod_src="$conf_dir/$ADDON_MOD_SRC"

strip=(-s)
[[ "${DEBUG:-0}" == 1 ]] && strip=(-g)

defs=(-DUNICODE -D_UNICODE -DWINVER=0x0A00 -D_WIN32_WINNT=0x0A00 -D_WIN32_IE=0x0A00
      -DNTDDI_VERSION=0x0A000008 -D__USE_MINGW_ANSI_STDIO=0)
flags=(-target x86_64-w64-mingw32 -O2 -ffp-exception-behavior=maytrap -mguard=cf-nochecks "${defs[@]}")
cxxflags=("${flags[@]}" -std=c++23)
# Windhawk's compiler carries the C++/WinRT headers. Another llvm-mingw (the CI's) gets them from
# CPPWINRT_INCLUDE, a folder that cppwinrt.exe wrote (it holds winrt/).
if [[ -n "${CPPWINRT_INCLUDE:-}" ]]; then
    cxxflags+=(-isystem "$CPPWINRT_INCLUDE")
fi
# The C++ runtime goes into each binary, so nothing like libc++.whl ships next to them.
static=(-static)

# Compiles one C file to obj/ unless the object is newer.
c_obj() {
    local src="$1" o="$obj/$2.o"
    shift 2
    if [[ ! -f "$o" || "$src" -nt "$o" ]]; then
        "$cxx" "${flags[@]}" -x c -c "$src" -o "$o" "$@"
    fi
    echo "$o"
}

build_runtime() {
    # A section per function and datum, as for the host, so the link drops what neither
    # an export nor DllMain reaches. The objects carry an rt_ prefix because c_obj goes
    # by date only and must not reuse ones built before without the sections.
    local mh="$root/third_party/minhook" zy="$root/third_party/zydis" objs=() srcs=() zydis=() f
    local gc=(-ffunction-sections -fdata-sections)
    for f in buffer hook trampoline; do
        objs+=("$(c_obj "$mh/src/$f.c" "rt_mh_$f" -I"$mh/include" "${gc[@]}")")
    done
    objs+=("$(c_obj "$mh/src/hde/hde64.c" rt_mh_hde64 -I"$mh/include" "${gc[@]}")")
    # Wh_Disasm is Zydis with its formatter, some 450 KB that only a mod calling it
    # needs. Every runtime exports PillRt_Disasm all the same: without ADDON_DISASM=1
    # it is runtime/disasm_stub.cpp, which fails, and build_mod refuses a mod that
    # imports it.
    for f in "$root"/runtime/*.cpp; do
        case "${f##*/}" in
            disasm.cpp|disasm_stub.cpp) ;;
            *) srcs+=("$f") ;;
        esac
    done
    if [[ "$ADDON_DISASM" == 1 ]]; then
        srcs+=("$root/runtime/disasm.cpp")
        zydis=(-I"$zy" -DZYDIS_STATIC_BUILD -DZYCORE_STATIC_BUILD)
        objs+=("$(c_obj "$zy/Zydis.c" rt_zydis "${zydis[@]}" "${gc[@]}")")
    else
        srcs+=("$root/runtime/disasm_stub.cpp")
    fi
    "$cxx" "${cxxflags[@]}" "${gc[@]}" -shared "${static[@]}" "${strip[@]}" \
        -I"$root/runtime/include" -I"$root/common" -I"$gen" -I"$mh/include" "${zydis[@]}" \
        "${srcs[@]}" "${objs[@]}" -Wl,--gc-sections \
        -Wl,--out-implib,"$obj/lib${name}Runtime.dll.a" \
        -o "$out/${name}Runtime.dll" -luser32 -ladvapi32 -lshlwapi
    echo "built $out/${name}Runtime.dll"
}

build_mod() {
    local src="${MOD_SRC:-$mod_src}" values=()
    [[ -n "${ADDON_VALUES_DEFAULTS:-}" ]] && values=(--values "$conf_dir/$ADDON_VALUES_DEFAULTS")
    python -I "$root/tools/make-schema.py" --defaults "$gen/settings_defaults.h" "${values[@]}" "$src"
    [[ -n "${ADDON_WORDS:-}" ]] && python -I "$root/tools/make-words.py" --out "$gen/pill_words.h" "$src" "$conf_dir/$ADDON_WORDS"
    # The libraries Windhawk links, from the mod's @compilerOptions line.
    local libs
    libs=$(sed -n 's#^// @compilerOptions *##p' "$src")
    # A section per function and datum, as for the runtime and the host: the link keeps
    # what PillAddonGetCallbacks (the one export), DllMain and the static constructors
    # reach, the mod's Wh_Mod* callbacks among them, and drops the rest of the static
    # C++ runtime.
    # shellcheck disable=SC2086
    "$cxx" "${cxxflags[@]}" -ffunction-sections -fdata-sections -shared "${static[@]}" "${strip[@]}" -DWH_MOD \
        -DWH_MOD_ID="L\"$ADDON_ID\"" -DWH_MOD_VERSION="L\"${ADDON_MOD_VERSION:-0.1}\"" \
        -I"$root/runtime/include" -I"$root/common" -I"$gen" -include "$root/runtime/include/windhawk_api.h" \
        -x c++ "$src" "$root/addon/addon_entry.cpp" \
        -x none "$obj/lib${name}Runtime.dll.a" -Wl,--gc-sections -o "$out/${name}.dll" $libs
    check_mod_imports
    echo "built $out/${name}.dll"
}

# The mod DLL's import table against what its runtime really has. A runtime built
# without Zydis still exports PillRt_Disasm (the stub, which fails), so a mod calling
# Wh_Disasm would link and then get nothing at run time: refused here instead.
check_mod_imports() {
    [[ "$ADDON_DISASM" == 1 ]] && return 0
    python -I - "$out/${name}.dll" PillRt_Disasm <<'EOF2'
import struct, sys

path, banned = sys.argv[1], sys.argv[2]
d = open(path, "rb").read()
pe = struct.unpack_from("<I", d, 0x3C)[0]
if d[pe:pe + 4] != b"PE\0\0" or struct.unpack_from("<H", d, pe + 24)[0] != 0x20B:
    sys.exit(f"{path}: not a PE32+ file")
sections = []
first = pe + 24 + struct.unpack_from("<H", d, pe + 20)[0]
for i in range(struct.unpack_from("<H", d, pe + 6)[0]):
    vsize, va, rsize, raw = struct.unpack_from("<IIII", d, first + i * 40 + 8)
    sections.append((va, max(vsize, rsize), raw))


def offset(rva):
    for va, size, raw in sections:
        if va <= rva < va + size:
            return rva - va + raw
    sys.exit(f"{path}: RVA {rva:#x} is in no section")


def text(at):
    return d[at:d.index(b"\0", at)].decode("ascii", "replace")


names = set()
table = struct.unpack_from("<I", d, pe + 24 + 112 + 8)[0]  # the import directory's RVA
at = offset(table) if table else None
while at is not None:
    lookup, _, _, dll, thunks = struct.unpack_from("<IIIII", d, at)
    if not dll:
        break
    entry = offset(lookup or thunks)
    while True:
        value = struct.unpack_from("<Q", d, entry)[0]
        if not value:
            break
        if not value >> 63:  # by name, not by ordinal
            names.add(text(offset(value & 0x7FFFFFFF) + 2))
        entry += 8
    at += 20
if banned in names:
    sys.exit(f"{path} imports {banned}, which this add-on's runtime has only as a stub: "
             'set ADDON_DISASM="1" in its addon.conf (the mod calls Wh_Disasm)')
EOF2
}

build_host() {
    # dbghelp, winhttp, wintrust, crypt32, bcrypt and wevtapi are not linked: the host
    # loads the System32 copies at their first use (host/sysdll.h), which a host that
    # only waits never reaches. A call that goes to one of them directly fails the link
    # here. Zydis is for the symbol porter (host/port_engine.cpp), which needs only its
    # decoder: the host's own object has a section per function, so the link drops the
    # formatter (~370 KB).
    # HOST_DEFS is own/drill/host.sh's, for a host that takes the drill for explorer.
    # Built for size (-Os after the shared -O2): nothing in the host runs hot. The Zydis
    # object has _os in its name because c_obj goes by date only and must not reuse one
    # built at -O2.
    local zy="$root/third_party/zydis" zobj
    zobj="$(c_obj "$zy/Zydis.c" zydis_host_os -I"$zy" -DZYDIS_STATIC_BUILD -DZYCORE_STATIC_BUILD \
        -Os -ffunction-sections -fdata-sections)"
    "$cxx" "${cxxflags[@]}" -Os -Wall -Wextra -municode -mwindows "${static[@]}" "${strip[@]}" \
        -I"$root/common" -I"$gen" -I"$zy" -DZYDIS_STATIC_BUILD -DZYCORE_STATIC_BUILD ${HOST_DEFS:-} \
        "$root"/host/*.cpp -x none "$zobj" -Wl,--gc-sections -o "$out/${name}Host.exe" \
        -lpsapi -ladvapi32 -lshell32 -luser32
    echo "built $out/${name}Host.exe"
}

build_own() {
    [[ "$ADDON_STAND_IN" == 1 ]] || return 0
    local f
    CXX="$cxx" OUT_DIR="$out/own" bash "$root/own/build.sh"
    CXX="$cxx" OUT_DIR="$out/own" bash "$root/own/build-pages.sh"
    for f in PillBar PillGuard PillPages; do cp "$out/own/$f.exe" "$out/"; done
}

build_widget() {
    case "$ADDON_ID" in
        brightness|keep-awake|memory-clean)
            CXX="$cxx" ADDON_CONF="$conf_dir/$(basename "$conf")" OUT_DIR="$out" PILL_ROOT="$root" \
                bash "$root/own/widget/build.sh"
            ;;
    esac
}

build_bundle() {
    python -I "$root/tools/symbol-list.py" "$mod_src" "$out/symbols.txt" "$out/symbols-meta.txt"
    # shellcheck disable=SC2086
    python -I "$root/tools/port-sources.py" "$root/tools/port-sources.txt" "$out/port-sources.txt" \
        $ADDON_SYMBOL_MODULES
    cp "$conf_dir/$ADDON_THIRD_PARTY" "$out/THIRD_PARTY.md"
    local tp="$root/third_party"
    {
        for f in "$tp/minhook/LICENSE.txt" "$tp/zydis/LICENSE" "$tp/zydis/LICENSE.zycore" \
                 "$tp/notices/COPYING.MinGW-w64-runtime.txt" "$tp/notices/LICENSE.cppwinrt.txt"; do
            printf '==== %s ====\n\n' "${f#$tp/}"
            cat "$f"
            printf '\n\n'
        done
    } > "$out/THIRD_PARTY_NOTICES.txt"
    if [[ "${ADDON_SCHEMA:-0}" == 1 ]]; then
        # Items kept in a file (records and the like) only for a Bloom that reads them; an
        # older Bloom drops a schema with a kind it doesn't know.
        files=()
        [[ "${ADDON_FILE_SETTINGS:-0}" == 1 ]] && files=(--with-files)
        [[ -n "${ADDON_NAMES_EN:-}" ]] && files+=(--names "$conf_dir/$ADDON_NAMES_EN")
        [[ -n "${ADDON_EASY:-}" ]] && files+=(--easy "$conf_dir/$ADDON_EASY")
        python -I "$root/tools/make-schema.py" --schema "$out/settings.schema.json" "${files[@]}" "$mod_src"
    fi
    python -I "$root/tools/make-manifest.py" "$out" "$gen/identity.json"
    echo "bundle in $out"
}

# Test-only binaries, kept out of the bundle: the crash mod for the safe-mode test and
# the offline Wh_Disasm check (only for a runtime with Zydis, ADDON_DISASM=1). Needs the
# runtime import library (target runtime).
build_tests() {
    local t="$out/../test"
    mkdir -p "$t"
    "$cxx" "${cxxflags[@]}" -shared "${static[@]}" -I"$root/runtime/include" \
        "$root/tools/crash-test-mod.cpp" -o "$t/CrashTest.dll"
    if [[ "$ADDON_DISASM" == 1 ]]; then
        "$cxx" "${cxxflags[@]}" -municode "${static[@]}" -I"$root/runtime/include" \
            "$root/tools/disasm-check.cpp" -x none "$obj/lib${name}Runtime.dll.a" -o "$t/disasm-check.exe"
    fi
    # The stand-in mod and the harness that plays host and explorer for it.
    mkdir -p "$t/gen"
    cat > "$t/gen/settings_defaults.h" <<'EOF2'
#pragma once
static const PillAddonDefault kSettingDefaults[] = {
    {L"test.number", 1, nullptr},
    {L"test.default", 42, nullptr},
    {L"test.negative", -1, nullptr},
    {L"test.reload", 0, nullptr},
    {L"test.choice", 0, L"glass"},
};
EOF2
    "$cxx" "${cxxflags[@]}" -shared "${static[@]}" -DWH_MOD -DWH_MOD_ID='L"harness"' \
        -I"$root/runtime/include" -I"$t/gen" -I"$root/tools" -include "$root/runtime/include/windhawk_api.h" \
        "$root/tools/harness-mod.cpp" "$root/addon/addon_entry.cpp" \
        -x none "$obj/lib${name}Runtime.dll.a" -o "$t/HarnessMod.dll" -lcomctl32
    "$cxx" "${cxxflags[@]}" -municode "${static[@]}" -g -gcodeview -Wl,--pdb="$t/runtime-harness.pdb" \
        -I"$root/common" -I"$gen" -I"$root/tools" "$root/tools/runtime-harness.cpp" -o "$t/runtime-harness.exe"
    echo "test binaries in $t"
}

targets=("$@")
[[ ${#targets[@]} -eq 0 ]] && targets=(all)
for t in "${targets[@]}"; do
    case "$t" in
        all) build_runtime; build_mod; build_host; build_own; build_widget; build_bundle ;;
        runtime) build_runtime ;;
        mod) build_mod ;;
        host) build_host ;;
        own) build_own ;;
        widget) build_widget ;;
        bundle) build_bundle ;;
        tests) build_tests ;;
        *) echo "unknown target $t" >&2; exit 2 ;;
    esac
done
