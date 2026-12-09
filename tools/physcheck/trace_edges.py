#!/usr/bin/env python3
# Umihara Kawase for the Casio Loopy
# Copyright (C) 2026 Derek Quenneville
# SPDX-License-Identifier: GPL-2.0-or-later
"""Check of docs/physics.md §5 "Census coverage and checks" (row "Edge cases
on the ROM code"): targeted runs of the ROM code in m65 (column wrap at the
map edges, the 80:E17A start-row quirk, start = end at pixel row 7).

  python tools/physcheck/trace_edges.py
"""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import m65  # noqa: E402

ROM = m65.load_rom()


def run(x0, y0, x1, y1, cells):
    cpu = m65.CPU(ROM)
    for (row, col), v in cells.items():
        cpu.wram[0x4100 + row * 64 + col] = v
    w = cpu.wram
    for a, v in ((0x88, x0), (0x8A, y0), (0x8C, x1), (0x8E, y1)):
        v &= 0xFFFF
        w[a] = v & 0xFF
        w[a + 1] = v >> 8
    cpu.M = cpu.XF = 0
    cpu.call(0xDDE9)
    g = lambda a: w[a] | (w[a + 1] << 8)
    return cpu.C, g(0xC0), g(0xC2), g(0x82)


FULL = 8 << 3   # shape 8 = full cell
# right edge, row 5 (row & 3 = 1): solid cell at row 6, column 0
print("wrap right row5 ->", run(508, 5 * 8 + 3, 520, 5 * 8 + 3,
                                {(6, 0): FULL}))
# right edge, row 7 (row & 3 = 3): solid cell at row 4, column 0
print("wrap right row7 ->", run(508, 7 * 8 + 3, 520, 7 * 8 + 3,
                                {(4, 0): FULL}))
# left edge, row 4 (row & 3 = 0): solid at row 7, column 63
print("wrap left row4  ->", run(3, 4 * 8 + 2, -10, 4 * 8 + 2,
                                {(7, 63): FULL}))
# E17A quirk: shape 12 (top 4 rows solid) in cell (10, 10); trace up
# from row 5 / 6 of that cell (x = 10*8+2)
S12 = 12 << 3
for ry in (5, 6):
    for d in (1, 2, 3, 4, 6):
        y0 = 10 * 8 + ry
        print("up from row %d, dy=-%d ->" % (ry, d),
              run(82, y0, 82, y0 - d, {(10, 10): S12}))
# start = end at row 7 of a cell: $82 moves one row down
print("point at row 7 ->", run(40, 7, 40, 7, {}))
