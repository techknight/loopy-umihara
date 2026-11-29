#!/usr/bin/env python3
# Umihara Kawase for the Casio Loopy
# Copyright (C) 2026 Derek Quenneville
# SPDX-License-Identifier: GPL-2.0-or-later
"""Check cited by docs/physics.md §5 "Wall walks and slope routines": scan
every field's cell map for the slope-chain cases of 80:CE86 / 80:CF0D.
Usage: python tools/physcheck/slope_scan.py

For every cell of a slope class (shapes 16/17, 18/19, 20/21, 22/23) this
replays 80:CE86 and 80:CF0D from that cell with the row step ($82) that the
wall-walk stubs pass (80:CCCE/80:CD38/80:CDC2/80:CE29) and reports any start
cell for which the routine returns with A != 0 (the case that sends 80:CCA1 /
80:CD95 to 80:CCCA / 80:CDBE with an 8-bit accumulator).

Maps and tables are read from the ROM at run time (tools/sfc.py); writes
nothing.
"""
import os
import sys

sys.path.insert(0, os.path.normpath(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..")))
import um_comp  # noqa: E402
import um_fields  # noqa: E402

rom = um_comp.Rom()


def tbl(addr, n):
    return list(rom.bytes(addr, n))


D23F = tbl(0x80D23F, 0x100)       # read past D2FE as the code bytes do
CEFD = tbl(0x80CEFD, 8)
CF05 = tbl(0x80CF05, 8)
CF84 = tbl(0x80CF84, 8)
CF8C = tbl(0x80CF8C, 8)
B1AB = tbl(0x80B1AB, 32)
B1CB = tbl(0x80B1CB, 32)


def build_mem(cells):
    """$7E:4000-$7E:51FF as built by 80:AF87 + 80:B15B (rows -4..67)."""
    mem = bytearray(0x1200)
    mem[0x100:0x1100] = cells
    for x in range(64):
        c = cells[x]
        v = B1AB[c >> 3] | (c & 7)
        for r in range(4):
            mem[r * 64 + x] = v
        c = cells[63 * 64 + x]
        v = B1CB[c >> 3] | (c & 7)
        for r in range(4):
            mem[0x1100 + r * 64 + x] = v
    return mem


class OutOfMap(Exception):
    pass


def rd(mem, o):
    if not 0 <= o < len(mem):
        raise OutOfMap(o)
    return mem[o]


def ce86(mem, x, s82):
    a = rd(mem, x) & 0xF8
    first = True
    m80 = 0
    y = x
    steps = 0
    while True:
        if not first:
            a = rd(mem, x) & 0xF8
            if a != m80:
                break
        first = False
        a ^= 8
        m80 = a
        y = x
        x += 1
        if not (a & 8):
            x += s82
        steps += 1
        if steps > 10000:
            raise RuntimeError("loop")
    x = y
    e = (m80 >> 3) & 7
    c8 = CEFD[e]
    t = CF05[e]
    if t == 0:
        return 0, x, c8, e
    if t == 1:
        v = rd(mem, x + 1) & 7
        if D23F[v] & 0x80:
            x += 1
        return D23F[v] & 0x80, x, c8, e
    x2 = x + s82
    v = (rd(mem, x2) | 7) ^ c8
    r = D23F[v] & 2
    if r:
        return r, x2, c8, e
    return 0, x, c8, e


def cf0d(mem, x, s82):
    a = rd(mem, x) & 0xF8
    first = True
    m80 = 0
    y = x
    steps = 0
    while True:
        if not first:
            a = rd(mem, x) & 0xF8
            if a != m80:
                break
        first = False
        a ^= 8
        m80 = a
        y = x
        x -= 1
        if a & 8:
            x -= s82
        steps += 1
        if steps > 10000:
            raise RuntimeError("loop")
    x = y
    e = (m80 >> 3) & 7
    c8 = CF84[e]
    t = CF8C[e]
    if t == 0:
        return 0, x, c8, e
    if t == 1:
        v = rd(mem, x - 1) & 7
        if D23F[v] & 1:
            x -= 1
        return D23F[v] & 1, x, c8, e
    x2 = x - s82
    v = (rd(mem, x2) | 7) ^ c8
    r = D23F[v] & 0x40
    if r:
        return r, x2, c8, e
    return 0, x, c8, e


# class (shape & $1E) -> (stub, row step $82, routine for $D0 bit 0 set, clear)
CLASSES = {
    0x16: ("80:CCCE walk 80:CCDB", -0x40, ce86, cf0d),
    0x12: ("80:CD38 walk 80:CD45", +0x40, ce86, cf0d),
    0x14: ("80:CDC2 walk 80:CDCF", +0x40, cf0d, ce86),
    0x10: ("80:CE29 walk 80:CE36", -0x40, cf0d, ce86),
}


EXITS = {}


def main():
    themes = {}
    seen = {}
    for i in range(64):
        p = um_fields.rd16(rom, um_fields.FIELD_PTRS + 2 * i)
        seen.setdefault(p, []).append(i)
    total_hits = 0
    shape_hist = {}
    for p in sorted(seen, key=lambda q: seen[q][0]):
        fid = seen[p][0]
        try:
            f = um_fields.Field(rom, fid, themes)
        except Exception as ex:  # noqa: BLE001
            print(f"field {fid:02X}: decode failed {ex}")
            continue
        cells = bytearray(f.cells)
        # 80:B03A-B061: a marker 1-3 at X rewrites the pair X, X+1 (shape 0
        # in both, 80:B099/B0B2/B0EF/B11F) and the scan skips X+1.
        o = 0
        while o < 0x1000:
            v = cells[o]
            if 1 <= v <= 3:
                if o + 1 < 0x1000:
                    cells[o + 1] = 3
                o += 2
            else:
                o += 1
        mem = build_mem(bytes(cells))
        hits = []
        nslope = 0
        big = 0
        for o in range(0x100, 0x1100):
            s = mem[o] >> 3
            shape_hist[s] = shape_hist.get(s, 0) + 1
            if s >= 24:
                big += 1
            cls = s & 0x1E
            if s < 16 or s > 23 or cls not in CLASSES:
                continue
            nslope += 1
            name, s82, r_set, r_clr = CLASSES[cls]
            for bit0, fn in ((1, r_set), (0, r_clr)):
                try:
                    a, x, c8, e = fn(mem, o, s82)
                except OutOfMap as ex:
                    hits.append((o, bit0, fn.__name__, "out of map", ex.args[0]))
                    continue
                tsel = (CF05 if fn is ce86 else CF8C)[e]
                key = (name, fn.__name__, e + 16, tsel)
                EXITS[key] = EXITS.get(key, 0) + 1
                if a:
                    hits.append((o, bit0, fn.__name__, f"A={a:02X} X={x:04X} e={e + 16}", None))
        ids = " ".join(f"{i:02X}" for i in seen[p])
        print(f"field {ids}: slope cells {nslope}, shapes>=24 {big}, A!=0 cases {len(hits)}")
        for o, bit0, fn, what, extra in hits:
            row = (o - 0x100) // 64
            col = (o - 0x100) % 64
            s = mem[o] >> 3
            print(f"   start cell row {row} col {col} shape {s} D0bit0={bit0} {fn}: {what}")
        total_hits += len(hits)
    print("total A!=0 / out-of-map cases:", total_hits)
    print("exits (stub, routine, expected shape e, table selector) -> start cells:")
    for k in sorted(EXITS):
        print("  ", k, EXITS[k])
    print("shape histogram (all fields):", dict(sorted(shape_hist.items())))


if __name__ == "__main__":
    main()
