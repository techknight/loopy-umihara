#!/usr/bin/env python3
# Umihara Kawase for the Casio Loopy
# Copyright (C) 2026 Derek Quenneville
# SPDX-License-Identifier: GPL-2.0-or-later
"""Read the block-level sampling profile a PROFILE=1 cartridge build leaves
in its save RAM at offset 0x1000 (platform/lp_profblock.c) and name the hot
translated blocks by their 65816 address (src/um_gen/blocks.txt, written by
tools/recomp65816.py for the same generation as the build).

  prof_blocks.py SAVFILE [--top N] [--frames F] [--blocks PATH]

Each sample is one 2 ms clock tick spent inside a chunk. The block marker
costs a store per block, so this ranks where the time goes; the cost bar
(platform/lp_main.c) is the measure of how much.
"""
import argparse
import bisect
import os
import struct
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("sav")
    ap.add_argument("--top", type=int, default=40)
    ap.add_argument("--frames", type=int, default=230, help="game frames profiled")
    ap.add_argument("--blocks", default=os.path.join(HERE, "..", "src", "um_gen", "blocks.txt"))
    args = ap.parse_args()

    data = open(args.sav, "rb").read()
    base = 0x1000
    if data[base:base + 4] != b"UMB1":
        raise SystemExit(f"{args.sav}: no block profile at 0x1000 (magic {data[base:base + 4]!r})")
    counted, outside, n = struct.unpack_from(">3I", data, base + 4)
    entries = [struct.unpack_from(">HH", data, base + 16 + 4 * i) for i in range(n)]

    addr = {}
    for line in open(args.blocks, encoding="utf-8"):
        if line.startswith("#"):
            continue
        k, a = line.split()
        addr[int(k)] = int(a, 16)
    starts = sorted(addr.values())

    def ms(k):
        return 2.0 * k / max(args.frames, 1)

    print(f"samples in chunks {counted} ({ms(counted):.1f} ms/frame), outside {outside} "
          f"({ms(outside):.1f} ms/frame), {n} blocks sampled")
    # Per routine: blocks grouped under the nearest preceding listing
    # subroutine would need the listing; group by 256-byte page instead.
    pages = {}
    for k, c in entries:
        a = addr.get(k, 0)
        pages[a & 0xFFFF00] = pages.get(a & 0xFFFF00, 0) + c
    print("\n-- hottest blocks")
    cum = 0
    for k, c in sorted(entries, key=lambda e: -e[1])[:args.top]:
        cum += c
        a = addr.get(k)
        nxt = starts[bisect.bisect_right(starts, a)] if a is not None and bisect.bisect_right(starts, a) < len(starts) else None
        span = f"-{nxt - 1:06X}" if nxt and (nxt >> 16) == (a >> 16) else ""
        print(f"  block {k:5d} {a:06X}{span:<8} {c:5d}  {ms(c):5.2f} ms  cum {100 * cum / max(counted, 1):5.1f}%")
    print("\n-- hottest pages")
    for p, c in sorted(pages.items(), key=lambda e: -e[1])[:20]:
        print(f"  {p:06X}xx {c:5d}  {ms(c):5.2f} ms")


if __name__ == "__main__":
    main()
