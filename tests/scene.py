#!/usr/bin/env python3
"""Synthetic moving scene, and scores against it.

SPDX-License-Identifier: GPL-3.0-or-later

    scene.py make <out.rgba> <w> <h> <frames> [step]      frames at times 0, 1, 2 ...
    scene.py score <out.rgba> <w> <h> <frames> <phase>... the added frames packplay wrote, against the scene
    scene.py same <a.rgba> <b.rgba>                       largest and mean difference
"""
import sys

import numpy as np


def texture(x, y):
    a = 0.5 + 0.22 * np.sin(x * 0.11 + 1.3 * np.sin(y * 0.031)) + 0.22 * np.sin(y * 0.093 + 1.7 * np.sin(x * 0.027))
    b = 0.5 + 0.35 * np.sin((x + y) * 0.047) * np.cos((x - 2 * y) * 0.019)
    c = 0.5 + 0.4 * np.sin(x * 0.021 + y * 0.013)
    return np.stack([a, b, c], -1)


def frame(w, h, t):
    k = h / 540.0
    y, x = np.mgrid[0:h, 0:w].astype(np.float32)
    x, y = x / k, y / k
    img = texture(x + 6.0 * t, y + 2.0 * t)
    for cx, cy, r, vx, vy, s in ((240, 200, 90, 14, 3, 0.3), (620, 330, 120, -10, 4, 0.7), (480, 120, 60, 4, 12, 0.1)):
        px, py = x - (cx + vx * t), y - (cy + vy * t)
        cover = np.clip(r - np.hypot(px, py), 0, 1)[..., None]
        body = 0.15 + 0.8 * texture(px * 1.7 + 300 * s, py * 1.7)[..., ::-1]
        img = img * (1 - cover) + body * cover
    out = np.empty((h, w, 4), np.uint8)
    out[..., :3] = np.clip(img * 255 + 0.5, 0, 255)
    out[..., 3] = 255
    return out


def psnr(a, b):
    e = np.mean((a[..., :3].astype(np.float64) - b[..., :3]) ** 2)
    return 99.0 if e == 0 else 10 * np.log10(255 * 255 / e)


def main():
    if sys.argv[1] == "same":
        a, b = (np.fromfile(p, np.uint8).astype(np.int16) for p in sys.argv[2:4])
        if a.size != b.size or not a.size:
            sys.exit(f"sizes {a.size} and {b.size}")
        d = np.abs(a - b)
        print(f"largest difference {d.max()}, mean {d.mean():.6f}, bytes that differ {100.0 * np.count_nonzero(d) / d.size:.4f} %")
        return
    w, h, n = (int(v) for v in sys.argv[3:6])
    if sys.argv[1] == "make":
        with open(sys.argv[2], "wb") as f:
            for t in range(n):
                f.write(frame(w, h, float(t)).tobytes())
        return
    phases = [float(v) for v in sys.argv[6:]]
    got = np.fromfile(sys.argv[2], np.uint8).reshape(n - 1, len(phases), h, w, 4)
    m = h // 12
    cut = np.s_[m:-m, m:-m]
    for k, p in enumerate(phases):
        rows = []
        for t in range(3, n):
            true = frame(w, h, t - 1 + p)[cut]
            old, new = frame(w, h, t - 1)[cut], frame(w, h, t)[cut]
            mix = np.clip(old.astype(np.float32) * (1 - p) + new.astype(np.float32) * p + 0.5, 0, 255).astype(np.uint8)
            rows.append((psnr(got[t - 1, k][cut], true), psnr(mix, true), max(psnr(old, true), psnr(new, true))))
        r = np.mean(rows, 0)
        print(f"phase {p:.4f}: generated {r[0]:.2f} dB, plain mix {r[1]:.2f} dB, nearest real frame {r[2]:.2f} dB")


main()
