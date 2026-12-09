#!/usr/bin/env python3
# Umihara Kawase for the Casio Loopy
# Copyright (C) 2026 Derek Quenneville
# SPDX-License-Identifier: GPL-2.0-or-later
"""One function's profiled cycles by 1 KB work RAM row, and its hottest
64-byte stretches: whether its hot code straddles a row boundary, which
the console charges for on every pass (docs/port-design.md, "What runs
from RAM"; the sprite builder's placement in tools/loopy.ld).

  row_heat.py PROFILE ELF SYMBOL      (SYMBOL as nm prints it, e.g. _um_hand_01E811)
"""
import collections
import os
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
from pc_profile import wsl_path  # noqa: E402

NM = "/home/techk/wonderful/toolchain/gcc-sh-elf/bin/sh-elf-nm"


def main():
    prof, elf, sym = sys.argv[1], sys.argv[2], sys.argv[3]
    out = subprocess.run(["wsl", NM, "-S", wsl_path(elf)], capture_output=True, text=True,
                         env=dict(os.environ, MSYS_NO_PATHCONV="1")).stdout
    start = size = None
    for line in out.splitlines():
        p = line.split()
        if len(p) == 4 and p[3] == sym:
            start, size = int(p[0], 16), int(p[1], 16)
    if start is None:
        sys.exit(f"{sym} not found")
    rows = collections.Counter()
    stretches = collections.Counter()
    for line in open(prof):
        if line.startswith("#"):
            continue
        a, n = line.split()
        a, n = int(a, 16), int(n)
        if start <= a < start + size:
            rows[a >> 10] += n
            stretches[a >> 6] += n
    print(f"{sym} at {start:08X}, {size} bytes, {start & 0x3FF:#x} into its first row")
    for r in sorted(rows):
        print(f"  row {r << 10:08X}: {rows[r]:13,d}")
    print("  hottest 64-byte stretches (offset into the function):")
    for s, n in stretches.most_common(8):
        print(f"    {s << 6:08X} (+{(s << 6) - start:#06x}) {n:13,d}")


if __name__ == "__main__":
    main()
