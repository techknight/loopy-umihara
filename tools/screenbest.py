#!/usr/bin/env python3
# Umihara Kawase for the Casio Loopy
# Copyright (C) 2026 Derek Quenneville
# SPDX-License-Identifier: GPL-2.0-or-later
"""For each original screenshot, find which of several port render sets
matches it best (renders of the same frame name made at different hook
offsets, `umhost shots` with UM_SHOT_SHIFT), to find how the original's
pictures line up with the port's frames.

  screenbest.py ORIGDIR LABEL=PORTDIR [LABEL=PORTDIR ...]
"""
import glob
import os
import sys
from collections import Counter

from PIL import Image


def score(pa, pb, w, h):
    eq = 0
    for y in range(h):
        for x in range(w):
            ca = pa[x, y]
            cb = pb[x, y]
            if (ca[0] >> 3, ca[1] >> 3, ca[2] >> 3) == (cb[0] >> 3, cb[1] >> 3, cb[2] >> 3):
                eq += 1
    return eq


def main():
    orig = sys.argv[1]
    sets = [a.split("=", 1) for a in sys.argv[2:]]
    best_count = Counter()
    exact = Counter()
    for op in sorted(glob.glob(os.path.join(orig, "f*.png"))):
        name = os.path.splitext(os.path.basename(op))[0]
        b = Image.open(op).convert("RGB")
        pb = b.load()
        w, h = b.size
        results = []
        for label, d in sets:
            pp = os.path.join(d, name + ".ppm")
            if not os.path.exists(pp):
                continue
            a = Image.open(pp).convert("RGB")
            results.append((score(a.load(), pb, w, h), label))
        if not results:
            continue
        results.sort(reverse=True)
        top, label = results[0]
        best_count[label] += 1
        if top == w * h:
            exact[label] += 1
        detail = "  ".join(f"{lab}:{100 * s / (w * h):6.2f}%" for s, lab in sorted(results, key=lambda r: r[1]))
        print(f"{name}: best {label} ({100 * top / (w * h):.2f}%)   {detail}")
    print("best:", dict(best_count), " exact:", dict(exact))


if __name__ == "__main__":
    main()
