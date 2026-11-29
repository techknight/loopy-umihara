# Umihara Kawase for the Casio Loopy
# Copyright (C) 2026 Derek Quenneville
# SPDX-License-Identifier: GPL-2.0-or-later
"""Check cited by docs/physics.md §4 "Phase plates": pool offsets of the
phase-plate runs (ids $10/$11, 82:90AB) per field: scan cells in order
(80:B03A), runs of equal marker bytes in a row (82:8177), size 4m+6 with
m = (n+1)>>1 (82:90B8-90C2, 82:8395). Maps are decoded from the ROM at run
time.

  python tools/physcheck/phase_plate_runs.py
"""
import os
import sys
sys.path.insert(0, os.path.normpath(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..")))
import um_comp, um_fields  # noqa: E401,E402
rom = um_comp.Rom()
groups = um_fields.distinct_ids(rom)
themes = {}
for p in sorted(groups, key=lambda p: groups[p][0]):
    fid = groups[p][0]
    f = um_fields.Field(rom, fid, themes)
    ids = [f.rec[0x14 + i] for i in range(7)]   # slots 1..7
    slots = [i + 1 for i, v in enumerate(ids) if v in (0x10, 0x11)]
    if not slots:
        continue
    cells = bytearray(f.cells)
    pool = 0
    out = []
    skip = -1
    for y in range(0x1000):
        if y == skip:
            continue
        v = cells[y]
        if 1 <= v <= 3 and y + 1 < 0x1000 and cells[y + 1] != 0:
            cells[y + 1] = 3      # 80:B08A/B0B7/B0D0: the pair's second byte becomes 3
            skip = y + 1          # (3 is skipped by 80:B03A? keep it out of the run scan)
            continue
        if 4 <= v <= 7 and (v in slots):
            n = 0
            x = y
            while x < 0x1000 and cells[x] == v and (x == y or (x & 0x3F) != 0):
                cells[x] = 0
                n += 1
                x += 1
            m = (n + 1) >> 1
            out.append((y, n, m, pool))
            pool += 4 * m + 6
    print('fields %s slots %s ids %s' % (' '.join('%02X' % i for i in groups[p]), slots, [hex(i) for i in ids]))
    for y, n, m, o in out:
        print('   cell %04X n=%d m=%d o=%04X' % (y, n, m, o))
    print('   pool end %04X' % pool)
