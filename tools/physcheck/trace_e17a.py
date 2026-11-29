#!/usr/bin/env python3
# Umihara Kawase for the Casio Loopy
# Copyright (C) 2026 Derek Quenneville
# SPDX-License-Identifier: GPL-2.0-or-later
"""Check cited by docs/physics.md §5 "Segment trace 80:DDE9" (the 80:E17A
row masks): effect of 80:E17A[5] and 80:E17A[6] on the start cell of an
upward vertical trace (80:E18A), per shape column mask of 81:9908, run on
the ROM code in m65 (tables read from the image at run time).

  python tools/physcheck/trace_e17a.py
"""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import m65  # noqa: E402

ROM = m65.load_rom()


def rb(a24):
    return ROM[((a24 >> 16) & 0x7F) * 0x8000 + (a24 & 0xFFFF) - 0x8000]


def top(m):
    return m.bit_length() - 1 if m else None


print("81:9908 column masks (bit n = row n), shapes 1-23:")
for s in range(1, 24):
    print("  shape %2d:" % s, " ".join("%02X" % rb(0x819908 + s * 8 + c)
                                      for c in range(8)))
print()
seen = set()
for cy in (5, 6):
    quirk = rb(0x80E17A + cy)
    ideal = (2 << cy) - 1
    for s in range(1, 24):
        for c in range(8):
            m = rb(0x819908 + s * 8 + c)
            if m & (1 << cy):
                continue          # start pixel itself solid: same result
            for end in range(0, cy + 1):
                # end row within the start cell (same-cell case), or 0
                lo = (0xFF << end) & 0xFF
                a = m & ideal & lo
                b = m & quirk & lo
                if top(a) != top(b):
                    key = (cy, s, m, end)
                    if key in seen:
                        continue
                    seen.add(key)
                    print("start row %d, shape %2d col %d mask %02X, end row %d:"
                          " correct %s, ROM %s" % (cy, s, c, m, end,
                                                  top(a), top(b)))
