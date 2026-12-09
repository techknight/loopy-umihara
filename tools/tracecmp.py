#!/usr/bin/env python3
# Umihara Kawase for the Casio Loopy
# Copyright (C) 2026 Derek Quenneville
# SPDX-License-Identifier: GPL-2.0-or-later
"""Compare two per-frame traces (mesen/wram_trace.lua and `umhost boot`).

Rows are "frame col1 col2 ..." with a shared header; frames are matched by
number. Reports, per column, the first frame that differs, and the count
of differing frames.

  tracecmp.py ORIGINAL PORT [--show N]
"""
import argparse


def load(path):
    header = None
    rows = {}
    for line in open(path):
        if line.startswith("#"):
            if header is None:
                header = line[1:].split()
            continue
        p = line.split()
        if p:
            rows[int(p[0])] = p[1:]
    return header, rows


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("original")
    ap.add_argument("port")
    ap.add_argument("--show", type=int, default=5)
    args = ap.parse_args()
    h, a = load(args.original)
    _, b = load(args.port)
    frames = sorted(set(a) & set(b))
    cols = h[1:] if h else [f"c{i}" for i in range(len(next(iter(a.values()))))]
    print(f"frames: original {len(a)}, port {len(b)}, compared {len(frames)}")
    first_any = None
    for i, name in enumerate(cols):
        diff = [f for f in frames if a[f][i] != b[f][i]]
        if diff:
            f = diff[0]
            print(f"  {name}: {len(diff)} differ, first at frame {f}: original {a[f][i]} port {b[f][i]}")
            first_any = f if first_any is None else min(first_any, f)
        else:
            print(f"  {name}: all equal")
    if first_any is not None:
        print(f"first differing frame: {first_any}")
        for f in [x for x in frames if x >= first_any][:args.show]:
            print(f"  {f}: original {' '.join(a[f])}")
            print(f"  {f}: port     {' '.join(b[f])}")


if __name__ == "__main__":
    main()
