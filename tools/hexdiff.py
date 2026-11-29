#!/usr/bin/env python3
# Umihara Kawase for the Casio Loopy
# Copyright (C) 2026 Derek Quenneville
# SPDX-License-Identifier: GPL-2.0-or-later
"""Diff two work-RAM hex dumps ("ADDR HEX..." lines, 32 bytes each) from
mesen/wram_trace.lua (DUMP_AT) and `umhost boot` (UM_DUMP_AT).

Prints differing byte runs with both values.

  hexdiff.py ORIGINAL PORT [--max N]
"""
import argparse


def load(path):
    mem = {}
    for line in open(path):
        p = line.split()
        if len(p) != 2:
            continue
        base = int(p[0], 16)
        data = bytes.fromhex(p[1])
        for i, b in enumerate(data):
            mem[base + i] = b
    return mem


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("original")
    ap.add_argument("port")
    ap.add_argument("--max", type=int, default=60)
    args = ap.parse_args()
    a = load(args.original)
    b = load(args.port)
    addrs = sorted(set(a) & set(b))
    runs = []
    run = None
    for x in addrs:
        if a[x] != b[x]:
            if run and x == run[1] + 1:
                run[1] = x
            else:
                run = [x, x]
                runs.append(run)
    total = sum(e - s + 1 for s, e in runs)
    print(f"compared {len(addrs)} bytes: {total} differ in {len(runs)} runs")
    for s, e in runs[:args.max]:
        n = min(e - s + 1, 16)
        oa = " ".join(f"{a[s + i]:02X}" for i in range(n))
        ob = " ".join(f"{b[s + i]:02X}" for i in range(n))
        more = " ..." if e - s + 1 > 16 else ""
        print(f"  ${s:05X}-${e:05X} ({e - s + 1}): original {oa}{more} | port {ob}{more}")


if __name__ == "__main__":
    main()
