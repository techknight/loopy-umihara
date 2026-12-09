#!/usr/bin/env python3
# Umihara Kawase for the Casio Loopy
# Copyright (C) 2026 Derek Quenneville
# SPDX-License-Identifier: GPL-2.0-or-later
"""Match LoopyMSE screenshots of the port (frame_NNNNNN.png, emulated frame
numbers) with reference renders of game frames (fNNNNN.ppm from
`umhost vidcmp ... DIR F1,F2,...`, DIR/ref/ holds the SNES reference).

The port shows one picture per game frame, but how many emulated frames a
game frame takes varies, so each screenshot is compared with every
reference frame in a window around the expected game frame and the best
match is reported. The first screenshot's window is the whole set; later
ones search from the previous match onwards (game frames never go back).
Pixels compare at 5 bits per channel.

  loopycmp.py SHOTDIR REFDIR [--window N]
"""
import argparse
import glob
import os
import re

from PIL import Image


try:
    import numpy as np
except ImportError:
    np = None


def load(path):
    im = Image.open(path).convert("RGB")
    raw = im.tobytes()
    if np is not None:
        return (np.frombuffer(raw, dtype=np.uint8) >> 3).tobytes()
    return bytes(c >> 3 for c in raw)


def score(a, b):
    n = len(a) // 3
    if np is not None:
        x = np.frombuffer(a, dtype=np.uint8).reshape(-1, 3)
        y = np.frombuffer(b, dtype=np.uint8).reshape(-1, 3)
        return int(np.all(x == y, axis=1).sum()), n
    eq = 0
    for i in range(n):
        j = 3 * i
        if a[j:j + 3] == b[j:j + 3]:
            eq += 1
    return eq, n


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("shots")
    ap.add_argument("ref")
    ap.add_argument("--window", type=int, default=60)
    args = ap.parse_args()
    refs = {}
    for p in glob.glob(os.path.join(args.ref, "f*.ppm")):
        refs[int(re.search(r"f(\d+)", os.path.basename(p)).group(1))] = p
    keys = sorted(refs)
    cache = {}
    prev = None
    tot_eq = tot = 0
    exact = 0
    shots = sorted(glob.glob(os.path.join(args.shots, "frame_*.png")))
    for sp in shots:
        s = load(sp)
        emu = int(re.search(r"frame_(\d+)", os.path.basename(sp)).group(1))
        # A game frame takes at least one emulated frame, so game frame
        # <= emulated frame; and game frames never go back.
        lo = 0 if prev is None else prev
        cand = [k for k in keys if lo <= k <= emu + 2]
        best = (-1, None)
        for k in cand:                       # exact first: cheap
            if k not in cache:
                cache[k] = load(refs[k])
            if cache[k] == s:
                best = (len(s) // 3, k)
                break
        if best[1] is None:
            for k in cand:
                eq, n = score(cache[k], s)
                if eq > best[0]:
                    best = (eq, k)
        eq, k = best
        n = len(s) // 3
        if k is None:
            print(f"{os.path.basename(sp)}: no reference in window")
            continue
        prev = k
        tot_eq += eq
        tot += n
        exact += eq == n
        print(f"{os.path.basename(sp)}: game frame {k}: {eq}/{n} ({100 * eq / n:.2f}%)")
    if tot:
        print(f"all: {len(shots)} shots, {exact} exact, {tot_eq}/{tot} ({100 * tot_eq / tot:.3f}%)")


if __name__ == "__main__":
    main()
