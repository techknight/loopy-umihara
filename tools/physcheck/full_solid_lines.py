# Umihara Kawase for the Casio Loopy
# Copyright (C) 2026 Derek Quenneville
# SPDX-License-Identifier: GPL-2.0-or-later
"""Map check cited by docs/physics.md §5 "Top level (80:C829-C886)", "Budget
and abort": for each field map, pixel columns solid in all 512 map rows and
pixel rows solid in all 512 columns (81:8800 solid test: 99C8[b & $F8 | r] &
($80 >> c)), and the border rows -1 (from row 0, table 80:B1AB) and 64 (row
63, 80:B1CB). Maps and tables are decoded from the ROM at run time.

  python tools/physcheck/full_solid_lines.py
"""
import os
import sys
sys.path.insert(0, os.path.normpath(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..")))
import um_comp, um_fields  # noqa: E401,E402

rom = um_comp.Rom()
T99C8 = [rom.byte(0x8199C8 + i) for i in range(256)]
B1AB = [rom.byte(0x80B1AB + i) for i in range(32)]
B1CB = [rom.byte(0x80B1CB + i) for i in range(32)]
themes = {}
groups = um_fields.distinct_ids(rom)


def solid(b, py, px):
    return T99C8[(b & 0xF8) | (py & 7)] & (0x80 >> (px & 7))


for p in sorted(groups, key=lambda p: groups[p][0]):
    fid = groups[p][0]
    try:
        f = um_fields.Field(rom, fid, themes)
    except Exception as e:
        print('field', fid, 'error', e)
        continue
    cells = f.cells
    top = [B1AB[cells[c] >> 3] | (cells[c] & 7) for c in range(64)]
    bot = [B1CB[cells[63 * 64 + c] >> 3] | (cells[63 * 64 + c] & 7) for c in range(64)]
    cols = []
    for x in range(512):
        if all(solid(cells[(y >> 3) * 64 + (x >> 3)], y, x) for y in range(512)):
            bt = solid(top[x >> 3], 7, x)
            bb = solid(bot[x >> 3], 0, x)
            cols.append((x, bool(bt), bool(bb)))
    rows = []
    for y in range(512):
        if all(solid(cells[(y >> 3) * 64 + (x >> 3)], y, x) for x in range(512)):
            rows.append(y)
    btop = all(solid(top[x >> 3], 7, x) for x in range(512))
    bbot = all(solid(bot[x >> 3], 0, x) for x in range(512))
    ids = ' '.join('%02X' % i for i in groups[p])
    def rng(xs):
        out = []
        for x in xs:
            if out and out[-1][1] == x - 1:
                out[-1][1] = x
            else:
                out.append([x, x])
        return ','.join('%d-%d' % (a, b) if a != b else '%d' % a for a, b in out)
    print('fields %s: full cols [%s] (border ok: %s) full rows [%s] border rows full: top %s bottom %s'
          % (ids, rng([c[0] for c in cols]), all(c[1] and c[2] for c in cols), rng(rows), btop, bbot))
