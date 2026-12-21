#!/usr/bin/env python3
"""spv2h.py <in.spv> <name> <out.h>

SPDX-License-Identifier: GPL-3.0-or-later
"""
import struct
import sys

data = open(sys.argv[1], "rb").read()
words = struct.unpack(f"<{len(data) // 4}I", data)
with open(sys.argv[3], "w", encoding="ascii") as f:
    f.write(f"#pragma once\n#include <cstdint>\nstatic const uint32_t {sys.argv[2]}[] = {{\n")
    for i in range(0, len(words), 8):
        f.write("    " + ", ".join(f"0x{w:08x}" for w in words[i:i + 8]) + ",\n")
    f.write("};\n")
