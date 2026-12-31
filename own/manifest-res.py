# SPDX-License-Identifier: GPL-3.0-only
"""Writes a program's manifest as a .res file, for a compiler that comes without a resource compiler.

Usage: manifest-res.py <manifest> <out.res>
"""
import struct
import sys

RT_MANIFEST, NAME, ENGLISH = 24, 1, 0x409


def entry(kind, name, data, language=0, flags=0):
    ids = struct.pack("<HHHH", 0xFFFF, kind, 0xFFFF, name)
    head = struct.pack("<II", len(data), 32) + ids + struct.pack("<IHHII", 0, flags, language, 0, 0)
    return head + data + b"\0" * (-len(data) % 4)


manifest = open(sys.argv[1], "rb").read()
with open(sys.argv[2], "wb") as f:
    f.write(entry(0, 0, b"") + entry(RT_MANIFEST, NAME, manifest, ENGLISH, 0x30))
