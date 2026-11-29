# Umihara Kawase for the Casio Loopy
# Copyright (C) 2026 Derek Quenneville
# SPDX-License-Identifier: GPL-2.0-or-later
"""Check of docs/physics.md §5 "Line pull on the player (80:A37C)" and the
"Verification" row "80:A37C pull": a Python model of 80:A37C (with the
sin/cos table 81:8000 read from the ROM at run time) against the exact
capture of mesen/line_pull_check.lua.

  python tools/physcheck/line_pull_model.py <ref>/re-physics/main/pull.txt
"""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from romutil import rw  # noqa: E402


def rd16(bank, addr):
    return rw((bank << 16) | addr)


def s16(v):
    v &= 0xFFFF
    return v - 0x10000 if v & 0x8000 else v


def sincos(a):
    y = rd16(0x81, 0x8000 + ((a * 2) & 0x7FE))
    x = rd16(0x81, 0x8000 + ((a * 2 + 0x200) & 0x7FE))
    return x, y


def m7(v16, b8):
    """Mode 7 multiply: 16-bit signed x 8-bit signed, X = word $2135,
    +1 if $2134 bit 7 (80:A40F-A43B)."""
    p = (s16(v16) * (b8 - 256 if b8 & 0x80 else b8)) & 0xFFFFFF
    r = (p >> 8) & 0xFFFF
    if p & 0x80:
        r = (r + 1) & 0xFFFF
    return r


def model(d, ang, carry_round):
    e = (int(d["0602"], 16) - int(d["0604"], 16)) & 0xFFFF
    e ^= 0x8000
    if e & 0x8000 or e == 0:
        return 0, 0, "zero"
    c = int(d["060C"], 16)
    if c != 0 and not (c & 0x8000):
        m = ((int(d["060E"], 16) + 8) >> 4) & 0xFF
        prod = m * (e & 0xFF)
        t = (((prod << 1) & 0xFFFF) >> 8) & 0xFF
        e = ((e + t) & 0xFFFF) >> 1
    x, y = sincos(ang)
    a0 = int(d["A0"], 16)
    f8 = int(d["F8"], 16)
    if (a0 & 6) == 6 and ((f8 >> 8) & 3):
        lr = (f8 >> 8) & 3
        right = lr & 1
        if right != (1 if x & 0x8000 else 0):
            pass  # BMI taken: bit 15 of (A ^ cos) set
        else:
            q = e >> 2
            if carry_round:
                e = (q + (q >> 1) + (q & 1)) & 0xFFFF
            else:
                e = q + (e >> 3)
    if e >= 0x1E:
        e = 0x1E
    return m7(x, e), m7(y, e), "pull"


def main():
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    path = sys.argv[1]
    cur = {}
    res = {True: [0, 0], False: [0, 0]}
    sc_bad = 0
    for line in open(path):
        p = line.split()
        kind, f = p[0], int(p[1])
        if kind == "IN":
            cur = {"f": f}
            for kv in p[2:]:
                k, v = kv.split("=")
                cur[k] = v
        elif kind == "ANG":
            cur["ang"] = int(p[2].split("=")[1], 16)
        elif kind == "SC":
            x = int(p[2].split("=")[1], 16)
            y = int(p[3].split("=")[1], 16)
            if (x, y) != sincos(cur["ang"]):
                sc_bad += 1
                print("sincos mismatch", f, hex(cur["ang"]), hex(x), hex(y), sincos(cur["ang"]))
        elif kind == "OUT":
            ox = p[2].split("=")[1]
            oy = p[3].split("=")[1]
            got = (int(ox, 16), int(oy, 16))
            for cr in (True, False):
                mx, my, _ = model(cur, cur["ang"], cr)
                ok = (mx, my) == got
                res[cr][0 if ok else 1] += 1
                if not ok:
                    print(("carry " if cr else "doc   ") + "miss", f, cur, "model", hex(mx), hex(my), "got", got)
        elif kind == "ZERO":
            pass
    print("with carry rounding: ok %d miss %d" % tuple(res[True]))
    print("doc e/4+e/8:         ok %d miss %d" % tuple(res[False]))
    print("sin/cos table mismatches:", sc_bad)


main()
