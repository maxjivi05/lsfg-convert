#!/usr/bin/env python3
"""Extract the numeric RCDATA shaders of a user's own Lossless Scaling DLL.

SPDX-License-Identifier: GPL-3.0-or-later

    extract.py <file.dll> <output folder>
"""
import os
import struct
import sys


def sections(d, pe):
    count, = struct.unpack_from("<H", d, pe + 6)
    opt, = struct.unpack_from("<H", d, pe + 20)
    base = pe + 24 + opt
    for i in range(count):
        vs, va, rs, ra = struct.unpack_from("<4I", d, base + i * 40 + 8)
        yield va, max(vs, rs), ra


def resources(d):
    if d[:2] != b"MZ":
        sys.exit("extract: not a Windows library")
    pe, = struct.unpack_from("<I", d, 0x3C)
    if d[pe:pe + 4] != b"PE\0\0":
        sys.exit("extract: not a Windows library")
    magic, = struct.unpack_from("<H", d, pe + 24)
    table = pe + 24 + (112 if magic == 0x20B else 96)
    rva, = struct.unpack_from("<I", d, table + 16)
    secs = list(sections(d, pe))

    def at(r):
        for va, size, raw in secs:
            if va <= r < va + size:
                return r - va + raw
        sys.exit("extract: broken resource table")

    root = at(rva)

    def entries(o):
        named, ids = struct.unpack_from("<HH", d, o + 12)
        for i in range(named + ids):
            name, data = struct.unpack_from("<II", d, o + 16 + i * 8)
            yield name, data

    for kind, data in entries(root):
        if kind != 10 or not data >> 31:
            continue
        for name, sub in entries(root + (data & 0x7FFFFFFF)):
            if name >> 31 or not sub >> 31:
                continue
            for _, leaf in entries(root + (sub & 0x7FFFFFFF)):
                if leaf >> 31:
                    continue
                r, size = struct.unpack_from("<II", d, root + leaf)
                o = at(r)
                if o + size <= len(d):
                    yield name, d[o:o + size]
                break


def main():
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    with open(sys.argv[1], "rb") as f:
        d = f.read()
    os.makedirs(sys.argv[2], mode=0o700, exist_ok=True)
    os.chmod(sys.argv[2], 0o700)
    counts = {}
    for name, blob in resources(d):
        kind = "spv" if blob[:4] == b"\x03\x02\x23\x07" else "dxbc" if blob[:4] == b"DXBC" else None
        if not kind:
            continue
        with open(os.path.join(sys.argv[2], f"{name}.{kind}"), "wb") as f:
            f.write(blob)
        counts[kind] = counts.get(kind, 0) + 1
    print("extract:", ", ".join(f"{v} {k}" for k, v in sorted(counts.items())) or "no shaders")


if __name__ == "__main__":
    main()
