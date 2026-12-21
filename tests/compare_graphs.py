#!/usr/bin/env python3
"""Compare the data flow of a graph text of lsfg-convert (--no-share) with FGNG's own LSFG 4 graph text.

SPDX-License-Identifier: GPL-3.0-or-later

    compare_graphs.py <ours.txt> <fgng pack_*.txt>
"""
import re
import sys

NAMES = {"pyramid": 401, "101": 402, "102": 403, "103": 404, "120": 432, "126": 432, "132": 432, "121": 410, "127": 426,
         "133": 415}
NAMES.update({str(104 + i): 416 + i for i in range(6)})
NAMES.update({str(110 + i): 427 + i for i in range(5)})
NAMES.update({str(115 + i): 405 + i for i in range(5)})
NAMES.update({str(122 + i): 422 + i for i in range(4)})
NAMES.update({str(128 + i): 411 + i for i in range(4)})


def read(path):
    images, lists = {}, {}
    now = None
    for line in open(path, encoding="utf-8"):
        w = line.split("#")[0].split()
        if not w:
            continue
        if w[0] == "image":
            images[w[1]] = (w[2], int(w[3]), int(w[4]), w[5])
        elif w[0] == "list":
            now = lists.setdefault((w[1], int(w[2])), [])
        elif w[0] == "pass":
            name = re.sub(r"'+$", "", w[1][1:])
            now.append((NAMES.get(name) or int(name), int(w[2]), int(w[3]), [], []))
        elif w[0] == "bind" and w[2] != "block":
            (now[-1][3] if w[2] == "read" else now[-1][4]).append((w[3], w[4] if w[2] == "read" else ""))
    return images, lists


def order(name):
    m = re.match(r"s\d+[fb]\d+\.(\d+)$", name)
    return (int(m.group(1)),) if m else ()


def flow(path, ours):
    images, lists = read(path)
    skip = lambda n: n.startswith(("SINK", "ZERO", "nothing", "spare", "SCRATCH"))
    state = 1
    writer = {}

    def outputs(p):
        o = [n for n, _ in p[4]]
        if ours and all(order(n) for n in o):
            o.sort(key=order)
        return [n for n in o if not skip(n)]

    for i, p in enumerate(lists[("real", 1 - state)]):
        for k, n in enumerate(outputs(p)):
            writer[n] = ("before", i, k)
    rows = []
    for kind in ("real", "added"):
        for i, p in enumerate(lists[(kind, state)]):
            reads = set()
            for n, edge in p[3]:
                if skip(n):
                    continue
                role = images[n][3]
                reads.add((writer.get(n, ("start",)) if role == "work" else (role,), edge))
            outs = outputs(p)
            rows.append((p[0], p[1], p[2], sorted(reads, key=str), [images[n][:3] for n in outs]))
            for k, n in enumerate(outs):
                writer[n] = (kind, i, k)
    return rows


a, b = flow(sys.argv[1], True), flow(sys.argv[2], False)
bad = sizes = 0
for i, (x, y) in enumerate(zip(a, b)):
    if x != y and x[0] in (401, 403) and x[0] == y[0] and x[3:] == y[3:]:
        sizes += 1
        print(f"shader {x[0]}: dispatch {x[1]} x {x[2]}, theirs {y[1]} x {y[2]}")
    elif x != y:
        bad += 1
        if bad <= 6:
            print(f"pass {i}: ours {x}\n        theirs {y}")
print(f"{len(a)} and {len(b)} passes, {bad} differ, {sizes} only in the dispatch size")
sys.exit(1 if bad or len(a) != len(b) else 0)
