#!/usr/bin/env python3
# Umihara Kawase for the Casio Loopy
# Copyright (C) 2026 Derek Quenneville
# SPDX-License-Identifier: GPL-2.0-or-later
"""Check of docs/physics.md §5 "Census coverage and checks" (row "Pixel
sequence closed form"): a closed form for the pixels the 80:DDE9 octant
loops visit (major M, minor m, both < 256, M >= m for x-major, M > m for
y-major):
  minor offset after k major steps = max(0, ceil((k*m - floor(M/2)) / M))
and that the last pixel is the end point. Uses the loop exactly as in the
pseudo-code (8-bit error, borrow test). No ROM data.

  python tools/physcheck/trace_closed_form.py
"""


def loop_x(M, m):
    """x-major as 80:DE86-DECB: returns list of (k, minor offset)."""
    err = M >> 1
    out = [(0, 0)]
    off = 0
    for k in range(1, M + 1):
        e = err - m
        if e < 0:
            err = (e + M) & 0xFF
            off += 1
        else:
            err = e
        out.append((k, off))
    return out


def loop_y(M, m):
    """y-major as 80:DED0-DF15 ($84 = m - 1, SBC with carry clear)."""
    err = M >> 1
    dm1 = (m - 1) & 0xFF
    out = [(0, 0)]
    off = 0
    for k in range(1, M + 1):
        e = err - dm1 - 1
        if e < 0:
            err = ((e & 0xFF) + M) & 0xFF
            off += 1
        else:
            err = e
        out.append((k, off))
    return out


def closed(M, m, k):
    h = M >> 1
    v = k * m - h
    if v <= 0:
        return 0
    return -(-v // M)


bad = 0
for M in range(1, 256):
    for m in range(0, M + 1):
        if m >= 1:
            for k, off in loop_x(M, m):
                if off != closed(M, m, k):
                    bad += 1
            if loop_x(M, m)[-1][1] != m:
                bad += 1
        if 1 <= m < M:
            for k, off in loop_y(M, m):
                if off != closed(M, m, k):
                    bad += 1
            if loop_y(M, m)[-1][1] != m:
                bad += 1
print("mismatches:", bad)
