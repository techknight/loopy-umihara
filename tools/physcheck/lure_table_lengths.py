#!/usr/bin/env python3
# Umihara Kawase for the Casio Loopy
# Copyright (C) 2026 Derek Quenneville
# SPDX-License-Identifier: GPL-2.0-or-later
"""Check cited by docs/physics.md §5 "Tables" (80:DC35 entry lengths): the
80:DC35 lure offset table read from the ROM at run time (tools/sfc.py),
compared with 12*(cos, sin), with its symmetry checked. Prints the
comparison and the entries that differ from round() / trunc().

  python tools/physcheck/lure_table_lengths.py
"""
import math
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from romutil import rom  # noqa: E402


def off(a):
    return ((a >> 16) & 0x7F) * 0x8000 + ((a & 0xFFFF) - 0x8000)


def s16(v):
    return v - 0x10000 if v & 0x8000 else v


def table(r):
    o = off(0x80DC35)
    t = []
    for k in range(64):
        dx = s16(r[o + 4 * k] | (r[o + 4 * k + 1] << 8))
        dy = s16(r[o + 4 * k + 2] | (r[o + 4 * k + 3] << 8))
        t.append((dx, dy))
    return t


def trunc(v):
    return int(v)  # toward zero


def main():
    r = rom()
    t = table(r)
    print("k  a8   dx  dy | 12cos   12sin  | round   | trunc")
    rmis = []
    tmis = []
    for k, (dx, dy) in enumerate(t):
        th = 2 * math.pi * k / 64
        c, s = 12 * math.cos(th), 12 * math.sin(th)
        rr = (int(math.floor(c + 0.5)), int(math.floor(s + 0.5)))
        tt = (trunc(c + (1e-9 if c > 0 else -1e-9)),
              trunc(s + (1e-9 if s > 0 else -1e-9)))
        flag = ""
        if rr != (dx, dy):
            rmis.append(k)
            flag += " R"
        if tt != (dx, dy):
            tmis.append(k)
            flag += " T"
        print(f"{k:2d} ${4*k:02X} {dx:4d} {dy:4d} | {c:7.3f} {s:7.3f} | "
              f"{rr[0]:3d} {rr[1]:3d} | {tt[0]:3d} {tt[1]:3d}{flag}")
    print("round mismatches:", len(rmis), rmis)
    print("trunc mismatches:", len(tmis), tmis)
    # quadrant symmetry: entry[k+16] = (-dy[k], dx[k])
    bad = [k for k in range(64)
           if t[(k + 16) % 64] != (-t[k][1], t[k][0])]
    print("rotation symmetry failures:", bad)
    # octant mirror: entry[16-k] = (dy[k], dx[k]) for k=0..16
    bad2 = [k for k in range(17) if t[16 - k] != (t[k][1], t[k][0])]
    print("octant mirror failures (k=0..16):", bad2)
    print("first octant:", t[:9])
    # euclidean length of each entry
    lens = sorted(set(round(math.hypot(dx, dy), 3) for dx, dy in t))
    print("lengths:", lens)
    # scales s for which trunc(s*(cos, sin)) reproduces every entry
    ok = []
    s = 11.5
    while s < 13.0:
        good = True
        for k, (dx, dy) in enumerate(t):
            th = 2 * math.pi * k / 64
            c, sn = s * math.cos(th), s * math.sin(th)
            if (trunc(c), trunc(sn)) != (dx, dy):
                good = False
                break
        if good:
            ok.append(s)
        s += 0.0005
    if ok:
        print(f"trunc(s*(cos,sin)) matches all 64 for s in [{ok[0]:.4f}, "
              f"{ok[-1]:.4f}] ({len(ok)} samples, step 0.0005)")
    else:
        print("no scale s reproduces the table by truncation")


if __name__ == "__main__":
    main()
