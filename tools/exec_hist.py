#!/usr/bin/env python3
# Umihara Kawase for the Casio Loopy
# Copyright (C) 2026 Derek Quenneville
# SPDX-License-Identifier: GPL-2.0-or-later
"""Execution-weighted instruction mix from mesen/exec_hist.lua's counts.

Joins ref/exec_hist.txt ("addr count") with the opcodes in the user's ROM
and prints how the executed instructions split by mnemonic, addressing
mode and mnemonic+mode, plus the hottest addresses. Speed work input only
(docs/port-design.md): it decides what code generation should make cheap,
never how the game behaves.

  python tools/exec_hist.py [--hist ../ref/exec_hist.txt] [--top 25]
"""
import argparse
import collections
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import dis65816 as D  # noqa: E402
import sfc  # noqa: E402


def lorom_offset(a):
    return (((a >> 16) & 0x3F) << 15) | (a & 0x7FFF)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--hist", default=os.path.join(HERE, "..", "..", "ref", "exec_hist.txt"))
    ap.add_argument("--top", type=int, default=25)
    args = ap.parse_args()

    rom = open(sfc.require().path, "rb").read()
    if len(rom) % 0x8000 == 0x200:
        rom = rom[0x200:]
    total = 0
    by_mn = collections.Counter()
    by_mode = collections.Counter()
    by_both = collections.Counter()
    hot = []
    frames = None
    for line in open(args.hist, encoding="utf-8"):
        if line.startswith("#"):
            frames = line.strip()
            continue
        a_s, n_s = line.split()
        a, n = int(a_s, 16), int(n_s)
        mn, mode = D.OPS[rom[lorom_offset(a)]]
        total += n
        by_mn[mn] += n
        by_mode[mode] += n
        by_both[f"{mn} {mode}"] += n
        hot.append((n, a, mn, mode))

    print(frames or "")
    print(f"instructions executed: {total}")
    for title, c in (("mnemonic", by_mn), ("mode", by_mode), ("mnemonic+mode", by_both)):
        print(f"\n-- by {title}")
        cum = 0
        for k, n in c.most_common(args.top):
            cum += n
            print(f"  {k:<12} {n:>9} {100 * n / total:5.1f}%  cum {100 * cum / total:5.1f}%")
    print("\n-- hottest addresses")
    for n, a, mn, mode in sorted(hot, reverse=True)[:args.top]:
        print(f"  {a | 0x800000 if a < 0x400000 else a:06X} {mn} {mode:<5} {n}")


if __name__ == "__main__":
    main()
