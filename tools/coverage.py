#!/usr/bin/env python3
# Umihara Kawase for the Casio Loopy
# Copyright (C) 2026 Derek Quenneville
# SPDX-License-Identifier: GPL-2.0-or-later
"""Compare code the original executed (ref/exec_pcs.txt from
mesen/exec_census.lua) with the static listing (build/um.lst).

Reports executed address ranges containing instruction starts that the
listing does not have -- code the tracer never reached, which needs an
entry in tools/um_entries*.txt (with the reason it is reached).

  coverage.py [--pcs PATH] [--lst PATH] [--min N]

The census records instruction addresses as ranges merged across gaps of
up to 4 bytes, so a range can include operand bytes; an address counts as
missing only if no listed instruction covers it.
"""
import argparse
import os
import re

HERE = os.path.dirname(os.path.abspath(__file__))
INST = re.compile(r"^\s+([0-9A-F]{2}):([0-9A-F]{4}) ([0-9A-F]+)\s")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--pcs", default=os.path.join(HERE, "..", "..", "ref", "exec_pcs.txt"))
    ap.add_argument("--lst", default=os.path.join(HERE, "..", "build", "um.lst"))
    ap.add_argument("--min", type=int, default=1,
                    help="only report missing runs of at least N bytes")
    args = ap.parse_args()

    covered = set()
    for line in open(args.lst):
        m = INST.match(line)
        if not m:
            continue
        a = ((int(m.group(1), 16) << 16) | int(m.group(2), 16)) & 0x7FFFFF
        n = len(m.group(3)) // 2
        covered.update(range(a, a + n))

    ranges = []
    for line in open(args.pcs):
        s, e = line.split()
        ranges.append((int(s, 16), int(e, 16)))

    missing = []
    total = 0
    for s, e in ranges:
        run = None
        for a in range(s, e + 1):
            total += 1
            if a in covered:
                if run and run[1] - run[0] + 1 >= args.min:
                    missing.append(run)
                run = None
            else:
                run = [a, a] if run is None else [run[0], a]
        if run and run[1] - run[0] + 1 >= args.min:
            missing.append(run)

    nbytes = sum(e - s + 1 for s, e in missing)
    print(f"executed ranges: {len(ranges)}, addresses spanned: {total}")
    print(f"not in listing: {len(missing)} runs, {nbytes} bytes")
    for s, e in missing:
        print(f"  {s >> 16:02X}:{s & 0xFFFF:04X}-{e & 0xFFFF:04X}  {e - s + 1}")


if __name__ == "__main__":
    main()
