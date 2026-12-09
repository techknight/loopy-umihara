#!/usr/bin/env python3
# Umihara Kawase for the Casio Loopy
# Copyright (C) 2026 Derek Quenneville
# SPDX-License-Identifier: GPL-2.0-or-later
"""Check of docs/physics.md §5 "Census coverage and checks" ("Trace and cross
product against the ROM code"): runs the ROM's 80:DDE9 and 80:DD35 in the
m65 interpreter on random synthetic maps / segments and compares with the
pseudo-code transcription trace_model.py. With a listing it also reports
which instructions of 80:DD35-E31F the interpreter never executed.

  python tools/physcheck/trace_check.py [N] [seed] [LISTING]
"""
import os
import random
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import m65  # noqa: E402
import trace_model as model  # noqa: E402

ROM = m65.load_rom()
DP_CMP = list(range(0x80, 0x90)) + list(range(0xC0, 0xCA)) + \
    list(range(0xF8, 0x100))


def rand_map(rng, w, density):
    # rows -4..-1 at $4000, rows 0..63 at $4100, row 64 copy at $5100
    for a in range(0x4000, 0x5200):
        r = rng.random()
        if r < density:
            shape = rng.randint(1, 23)
            w[a] = (shape << 3) | rng.randint(0, 7)
        elif r < density + 0.05:
            w[a] = rng.randint(1, 7)       # markers (shape 0)
        else:
            w[a] = 0


def rand_point(rng, near=None):
    if near is None:
        x = rng.choice([rng.randint(0, 0x1FF), rng.randint(-24, 0x21F)])
        y = rng.choice([rng.randint(0, 0x1FF), rng.randint(-40, 0x23F),
                        rng.randint(0, 0x1FF)])
        return x & 0xFFFF, y & 0xFFFF
    x0, y0 = near
    k = rng.random()
    if k < 0.03:
        return ((x0 + rng.randint(-330, 330)) & 0xFFFF,
                (y0 + rng.randint(-330, 330)) & 0xFFFF)
    if k < 0.1:
        return x0, (y0 + rng.randint(-130, 130)) & 0xFFFF    # vertical
    if k < 0.2:
        return (x0 + rng.randint(-130, 130)) & 0xFFFF, y0    # horizontal
    if k < 0.25:
        d = rng.randint(-100, 100)
        return (x0 + d) & 0xFFFF, (y0 + rng.choice([d, -d])) & 0xFFFF
    if k < 0.27:
        return x0, y0
    return ((x0 + rng.randint(-140, 140)) & 0xFFFF,
            (y0 + rng.randint(-140, 140)) & 0xFFFF)


def setup(rng, density):
    cpu = m65.CPU(ROM)
    rand_map(rng, cpu.wram, density)
    for a in range(0x80, 0x100):
        cpu.wram[a] = rng.randint(0, 255)
    for k in range(8):
        v = rng.choice([0, 0, 1, -1, 2, -2, 3])
        cpu.wram[0x440 + 2 * k] = v & 0xFF
        cpu.wram[0x441 + 2 * k] = (v >> 8) & 0xFF
    return cpu


def run_dde9(rng, density):
    cpu = setup(rng, density)
    p0 = rand_point(rng)
    p1 = rand_point(rng, p0)
    w = cpu.wram
    for a, v in ((0x88, p0[0]), (0x8A, p0[1]), (0x8C, p1[0]), (0x8E, p1[1])):
        w[a] = v & 0xFF
        w[a + 1] = v >> 8
    mw = bytearray(w)
    m = model.Model(ROM, mw)
    mc, mmx = m.dde9()
    cpu.M = cpu.XF = 0
    cpu.call(0xDDE9)
    cmx = "%d%d" % (cpu.M, cpu.XF)
    bad = []
    if cpu.C != mc:
        bad.append("carry rom=%d model=%d" % (cpu.C, mc))
    if cmx != mmx:
        bad.append("mx rom=%s model=%s" % (cmx, mmx))
    if cpu.D != 0:
        bad.append("D")
    for a in DP_CMP:
        if w[a] != mw[a]:
            bad.append("$%02X rom=%02X model=%02X" % (a, w[a], mw[a]))
    return bad, (p0, p1, cpu.C, w[0xC8])


def run_dd35(rng, density):
    cpu = setup(rng, density)
    w = cpu.wram
    n0 = rand_point(rng)
    n1 = rand_point(rng, n0)
    c = rand_point(rng, n0) if rng.random() < 0.8 else rand_point(rng)
    if rng.random() < 0.1:
        c = (rng.choice([0x200, 0x2F0, 0xFFF0, 0x7FFF, 0x8000]), c[1])
    if rng.random() < 0.1:
        c = (c[0], rng.choice([0x200, 0x2F0, 0xFFF0, 0x7FFF, 0x8000]))
    for a, v in ((0x504, n0[0]), (0x506, n0[1]), (0x514, n1[0]),
                 (0x516, n1[1]), (0xC0, c[0]), (0xC2, c[1])):
        w[a] = v & 0xFF
        w[a + 1] = v >> 8
    mw = bytearray(w)
    m = model.Model(ROM, mw)
    ma = m.dd35()
    cpu.M = cpu.XF = 0
    cpu.call(0xDD35)
    bad = []
    if cpu.A != ma:
        bad.append("A rom=%04X model=%04X" % (cpu.A, ma))
    for a in DP_CMP:
        if w[a] != mw[a]:
            bad.append("$%02X rom=%02X model=%02X" % (a, w[a], mw[a]))
    # sign check vs exact cross product when all differences are < 256
    return bad, None


def main():
    n = int(sys.argv[1]) if len(sys.argv) > 1 else 20000
    seed = int(sys.argv[2]) if len(sys.argv) > 2 else 1
    rng = random.Random(seed)
    stats = {}
    fails = 0
    for i in range(n):
        density = rng.choice([0.0, 0.05, 0.2, 0.5])
        bad, info = run_dde9(rng, density)
        if info:
            key = (info[3], info[2])
            stats[key] = stats.get(key, 0) + 1
        if bad:
            fails += 1
            if fails <= 10:
                print("DDE9 case", i, info, bad[:6])
    print("DDE9: %d cases, %d mismatches" % (n, fails))
    print("  (octant*2, carry) counts:", dict(sorted(stats.items())))
    f2 = 0
    for i in range(n // 4):
        density = rng.choice([0.0, 0.3, 0.7])
        bad, _ = run_dd35(rng, density)
        if bad:
            f2 += 1
            if f2 <= 10:
                print("DD35 case", i, bad[:6])
    print("DD35: %d cases, %d mismatches" % (n // 4, f2))
    # coverage of 80:DD35-E31F by the interpreter (instruction starts)
    if len(sys.argv) <= 3:
        return
    lst = open(sys.argv[3], encoding="utf-8", errors="replace").read().splitlines()
    import re
    starts = []
    for ln in lst:
        mm = re.match(r"^  80:([0-9A-F]{4}) ", ln)
        if mm:
            a = int(mm.group(1), 16)
            if 0xDD35 <= a <= 0xE31F:
                starts.append(a)
    miss = [a for a in starts if a not in m65.CPU.covered]
    print("instructions in listing: %d, never executed here: %d" %
          (len(starts), len(miss)))
    print("  missed:", " ".join("%04X" % a for a in miss))


if __name__ == "__main__":
    main()
