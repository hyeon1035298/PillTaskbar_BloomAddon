#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-only
#
# Makes one .exe that puts a test build into a tester's Bloom (tools/test-setup/test-setup.cpp):
# the files of the bundle tools/build-addon.sh wrote (those its addon.json lists, and addon.json),
# LICENSE, and a SOURCE.txt naming the commit, compiled in.
# Usage: tools/make-test-setup.sh <bundle dir> <output .exe>
# The bundle's version must be a test one (0.4.6-t01): a release goes out through the release
# workflow, never this way.
set -euo pipefail

root="$(cd "$(dirname "$0")/.." && pwd)"
cxx="${CXX:-/c/Program Files/Windhawk/Compiler/bin/clang++.exe}"
bundle="$(cd "$1" && pwd)"
out="$2"
gen="$bundle/test-setup"
mkdir -p "$gen"

read -r id version source < <(python -I -c '
import json, sys
m = json.load(open(sys.argv[1], encoding="utf-8"))
print(m["id"], m["version"], m["source"])
' "$bundle/addon.json")
if [[ "$version" != *-* ]]; then
    echo "$version is not a test version (like 0.4.6-t01)" >&2
    exit 1
fi

{
    echo "Source: $source"
    echo "Test build: $version"
    echo "Commit: $(git -C "$root" rev-parse HEAD)"
} > "$gen/SOURCE.txt"

# payload.h: the names in kFiles, each file's bytes through #embed.
python -I - "$bundle" "$gen" "$root/LICENSE" "$id" "$version" > "$gen/payload.h" <<'EOF'
import json, os, sys
bundle, gen, license_path, addon_id, version = sys.argv[1:6]
manifest = json.load(open(os.path.join(bundle, "addon.json"), encoding="utf-8"))
files = [(name, os.path.join(bundle, name)) for name in manifest["files"]]
files += [("addon.json", os.path.join(bundle, "addon.json")),
          ("LICENSE", license_path),
          ("SOURCE.txt", os.path.join(gen, "SOURCE.txt"))]
print("#pragma once")
print("#include <cstddef>")
print(f'constexpr wchar_t kAddonId[] = L"{addon_id}";')
print(f'constexpr wchar_t kAddonVersion[] = L"{version}";')
print("struct PayloadFile { const wchar_t* name; const unsigned char* data; size_t size; };")
for i, (name, path) in enumerate(files):
    if os.path.getsize(path) == 0:
        sys.exit(f"{name} is empty")
    print(f"static const unsigned char kFile{i}[] = {{")
    print(f'#embed "{os.path.abspath(path).replace(os.sep, "/")}"')
    print("};")
print("static const PayloadFile kFiles[] = {")
for i, (name, _) in enumerate(files):
    print(f'    {{L"{name}", kFile{i}, sizeof(kFile{i})}},')
print("};")
EOF

"$cxx" -target x86_64-w64-mingw32 -O2 -std=c++23 -Wno-c23-extensions -municode -mwindows -static -s \
    -DUNICODE -D_UNICODE -I"$gen" "$root/tools/test-setup/test-setup.cpp" -o "$out"
echo "$id $version -> $out ($(wc -c < "$out") bytes)"
