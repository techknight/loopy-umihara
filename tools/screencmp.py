#!/usr/bin/env python3
# Umihara Kawase for the Casio Loopy
# Copyright (C) 2026 Derek Quenneville
# SPDX-License-Identifier: GPL-2.0-or-later
"""Compare the port's rendered frames (umhost shots: fNNNNN.ppm) with the
original's screenshots (mesen/screen_trace.lua: fNNNNN.png).

For each frame in both directories: equal pixels, rows that differ, and a
difference image (differing pixels in red over a dimmed original) written
to OUT/fNNNNN_diff.png. Pixels are compared at 5 bits per channel, the
precision both sides have.

  screencmp.py PORTDIR ORIGDIR [--out DIR]
"""
import argparse
import glob
import os

from PIL import Image


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("port")
    ap.add_argument("orig")
    ap.add_argument("--out")
    args = ap.parse_args()
    out = args.out or os.path.join(args.port, "diff")
    os.makedirs(out, exist_ok=True)
    total_eq = total = 0
    for pp in sorted(glob.glob(os.path.join(args.port, "f*.ppm"))):
        name = os.path.splitext(os.path.basename(pp))[0]
        op = os.path.join(args.orig, name + ".png")
        if not os.path.exists(op):
            continue
        a = Image.open(pp).convert("RGB")
        b = Image.open(op).convert("RGB")
        if a.size != b.size:
            print(f"{name}: size {a.size} vs {b.size}")
            continue
        pa, pb = a.load(), b.load()
        w, h = a.size
        eq = 0
        rows = []
        d = Image.new("RGB", (w, h))
        pd = d.load()
        for y in range(h):
            row_diff = False
            for x in range(w):
                ca = tuple(c >> 3 for c in pa[x, y])
                cb = tuple(c >> 3 for c in pb[x, y])
                if ca == cb:
                    eq += 1
                    pd[x, y] = tuple(c // 3 for c in pb[x, y])
                else:
                    row_diff = True
                    pd[x, y] = (255, 0, 0)
            if row_diff:
                rows.append(y)
        d.save(os.path.join(out, name + "_diff.png"))
        total_eq += eq
        total += w * h
        print(f"{name}: {eq}/{w * h} equal ({100 * eq / (w * h):.2f}%), "
              f"{len(rows)} rows differ{(' from ' + str(rows[0])) if rows else ''}")
    if total:
        print(f"all: {total_eq}/{total} ({100 * total_eq / total:.2f}%)")


if __name__ == "__main__":
    main()
