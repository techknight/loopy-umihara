#!/usr/bin/env python3
# Umihara Kawase for the Casio Loopy
# Copyright (C) 2026 Derek Quenneville
# SPDX-License-Identifier: GPL-2.0-or-later
"""Functions of a cartridge build ranked for placement in faster memory.

Charges a LoopyMSE --pc-profile (loopymse-prof --console-cost) to the
functions of the build's ELF by symbol address and size, and lists them by
cycles a byte with where each runs from (cart ROM 0E..., work RAM 09...,
the CPU's on-chip RAM 0F...): what is worth moving to RAM or on-chip
(docs/port-design.md, "What runs from RAM"). tools/ram_chunks.py does the
same for the translated chunks alone.

  hot_functions.py PROFILE ELF [--top N] [--rom] [--by-share]

--rom lists only functions still in cartridge ROM (chunks left out);
--by-share orders by share of all cycles instead of cycles a byte.
"""
import argparse
import bisect
import os
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
from pc_profile import wsl_path  # noqa: E402

NM = "/home/techk/wonderful/toolchain/gcc-sh-elf/bin/sh-elf-nm"


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("profile")
    ap.add_argument("elf")
    ap.add_argument("--top", type=int, default=40)
    ap.add_argument("--rom", action="store_true", help="only functions in cartridge ROM, chunks left out")
    ap.add_argument("--by-share", action="store_true", help="order by share of all cycles")
    args = ap.parse_args()

    out = subprocess.run(["wsl", NM, "-S", "-n", wsl_path(args.elf)], capture_output=True, text=True,
                         env=dict(os.environ, MSYS_NO_PATHCONV="1")).stdout
    syms = []
    for line in out.splitlines():
        p = line.split()
        if len(p) == 4 and p[2] in "tT" and int(p[1], 16):
            syms.append((int(p[0], 16), int(p[1], 16), p[3]))
    syms.sort()
    starts = [s[0] for s in syms]
    cyc = [0] * len(syms)
    total = 0
    for line in open(args.profile):
        if line.startswith("#"):
            continue
        a, n = line.split()
        a, n = int(a, 16), int(n)
        total += n
        k = bisect.bisect_right(starts, a) - 1
        if k >= 0 and a < syms[k][0] + syms[k][1]:
            cyc[k] += n
    pick = range(len(syms))
    if args.rom:
        pick = [i for i in pick if (syms[i][0] >> 24) == 0x0E and not syms[i][2].startswith("_um_chunk")]
    key = (lambda i: -cyc[i]) if args.by_share else (lambda i: -cyc[i] / syms[i][1])
    where = {0x09: "RAM", 0x0E: "ROM", 0x0F: "chip"}
    print(f"{'function':28s} {'where':5s} {'bytes':>7s} {'cycles':>14s} {'share':>6s} {'cyc/byte':>9s}")
    for i in sorted(pick, key=key)[:args.top]:
        a, size, name = syms[i]
        print(f"{name[:28]:28s} {where.get(a >> 24, f'{a >> 24:02X}'):5s} {size:7d} {cyc[i]:14,d} "
              f"{100 * cyc[i] / max(total, 1):5.2f}% {cyc[i] / size:9.0f}")


if __name__ == "__main__":
    main()
