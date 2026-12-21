#!/usr/bin/env python3
"""Count the GFX10 instructions of a folder kept by lsfg-convert, weighted by the threads of each pass.

SPDX-License-Identifier: GPL-3.0-or-later

    cost.py <folder>
"""
import re
import struct
import sys


def count(code):
    at, total, images = 0, 0, 0
    words = struct.unpack(f"<{len(code) // 4}I", code)
    while at < len(words):
        w = words[at]
        size = 1
        if w >> 31 == 0:
            source, op = w & 511, w >> 25 & 63
            size += source in (255, 249, 250, 233, 234) or (op in (44, 45, 55, 56) and op < 62)
        elif w >> 30 == 2:
            if w >> 23 == 0b101111111:
                if w >> 16 & 127 == 1:
                    return total + 1, images
            elif w >> 23 == 0b101111101:
                size += w & 255 == 255
            elif w >> 28 == 0b1011 and w >> 23 != 0b101111110:
                size += w >> 23 & 31 == 21
            else:
                size += w & 255 == 255 or w >> 8 & 255 == 255
        elif w >> 26 == 0b110010:
            size = 1
        elif w >> 26 in (0b110101, 0b110011):
            second = words[at + 1]
            size = 2 + any(second >> s & 511 == 255 for s in (0, 9, 18))
        elif w >> 26 == 0b111100:
            size, images = 2 + (w >> 1 & 3), images + 1
        elif w >> 26 in (0b111101, 0b110110, 0b110111, 0b111000, 0b111010, 0b111110):
            size = 2
        else:
            raise SystemExit(f"unknown encoding {w:08x} at word {at}")
        at += size
        total += 1
    raise SystemExit("the code does not end")


def main():
    folder = sys.argv[1]
    shaders, sums, now = {}, {}, None
    for line in open(f"{folder}/graph.txt", encoding="utf-8"):
        w = line.split("#")[0].split()
        if not w:
            continue
        if w[0] == "shader":
            i = len(shaders)
            blob = open(f"{folder}/{i}.ngs", "rb").read()
            head = struct.unpack_from("<7I", blob, 0)
            instructions, images = count(blob[head[1]:head[1] + head[2]])
            shaders[w[1]] = (instructions, images, head[4] * head[5] * head[6])
        elif w[0] == "list":
            now = (w[1], w[2])
            sums.setdefault(now, [0, 0, 0, 0])
        elif w[0] == "pass":
            n, images, group = shaders[w[1]]
            threads = int(w[2]) * int(w[3]) * group
            s = sums[now]
            s[0] += 1
            s[1] += threads
            s[2] += threads * n
            s[3] += threads * images
    print(f"{len(shaders)} shaders, {sum(s[0] for s in shaders.values())} instructions, longest {max(s[0] for s in shaders.values())}")
    for key, s in sums.items():
        print(f"list {' '.join(key)}: {s[0]} passes, {s[1] / 1e6:.2f} M threads, {s[2] / 1e9:.3f} G instructions, {s[3] / 1e6:.1f} M image accesses")


main()
