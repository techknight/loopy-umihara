# Umihara Kawase for the Casio Loopy
# Copyright (C) 2026 Derek Quenneville
# SPDX-License-Identifier: GPL-2.0-or-later
"""Python transcription of the collision pseudo-code of docs/physics.md §4
("Pixel queries", "Move with collision (81:8B82)"), used only to check the
reading against Mesen logs (tools/physcheck/collision_verify.py, §4
"Collision verification").

Every function follows the instruction ranges quoted in the comments.
Memory: `mem(addr24)` returns a WRAM byte (raises KeyError when the log
window does not hold it). ROM tables are read from the ROM image at run
time (tools/sfc.py); none is copied here.
"""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from romutil import rom as _romdata  # noqa: E402

ROM = _romdata()


def rb(addr):
    """ROM byte at bank:addr (LoROM)."""
    bank = (addr >> 16) & 0x7F
    return ROM[bank * 0x8000 + ((addr & 0xFFFF) - 0x8000)]


def rw(addr):
    return rb(addr) | (rb(addr + 1) << 8)


M = 0xFFFF


def swap(v):
    return ((v & 0xFF) << 8) | ((v >> 8) & 0xFF)


class Path:
    def __init__(self):
        self.tags = []

    def __call__(self, t):
        self.tags.append(t)


def map_byte(mem, off):
    """$7E:4000 + off, 24-bit add (off is a 16-bit index)."""
    return mem(0x7E4000 + off)


def map_word(mem, base, x):
    a = base + x
    return mem(a) | (mem(a + 1) << 8)


# ---------------------------------------------------------------- 81:906F
def cols906f(mem, x, c):
    """81:906F-90D9.  X = map index from $7E:4000, c = $80 (0..7)."""
    s = map_word(mem, 0x7E4000, x) & 0x00F8                # 906F-9073
    acc = 0
    if s:                                                  # 9076
        idx = s | c                                        # 9078-907B
        y = ((c >> 1) | 0xFFFC) & M                        # 907C-9082
        while True:                                        # 9086-908C
            acc |= rw(0x819908 + idx)
            idx += 2
            y = (y + 1) & M
            if y == 0:
                break
    r82 = acc                                              # 908F
    if c >= 3:                                             # 9091-9096
        x = (x + 1) & M                                    # 9098
        s = map_word(mem, 0x7E4000, x) & 0x00F8            # 9099-909D
        if s:                                              # 90A0
            r82 |= (rw(0x819908 + s) | rw(0x81990A + s) |
                    rw(0x81990C + s) | rw(0x81990E + s))   # 90A2-90AF
    s = map_word(mem, 0x7E4001, x) & 0x00F8                # 90B1-90B5
    if s:                                                  # 90B8
        idx = s                                            # 90BA
        n = ((c + 5) >> 1) & 3                             # 90BB-90C5
        acc = r82                                          # 90C6
        while True:                                        # 90C8-90CE
            acc |= rw(0x819908 + idx)
            idx += 2
            n -= 1
            if n < 0:
                break
        return acc & 0xFF                                  # 90D0
    return r82 & 0xFF                                      # 90D4-90D6


# ---------------------------------------------------------------- 81:8B82
def move(mem, a2, a4, a6, a8, aa, trace=None):
    """81:8B82.  Returns dict with CA, A2, A4, A6 and passes."""
    t = trace or Path()
    d = {}
    CA = 0                                                 # 8B87
    r8C = (a4 - 0x01C0) & M                                # 8B89-8B8F
    a = (r8C + a8) & M                                     # 8B91-8B92
    if a < 0x7CC0:                                         # 8B94-8B97
        r88 = a
    elif a < 0xC000:                                       # 8B99-8B9C
        CA |= 0x1000; r88 = 0x7CBF                         # 8BA8-8BAD
        t("clampR")
    else:
        CA |= 0x2000; r88 = 0                              # 8B9E-8BA3
        t("clampL")
    r8E = (a6 - 0x0340 - a2) & M                           # 8BB2-8BBB
    rCE = (r8E + aa) & M                                   # 8BBD-8BC0
    passes = 0
    rC0 = 0
    while True:
        # ---- PASS 8BC2
        passes += 1
        r8A = rCE                                          # 8BC4-8BC6
        a2 = 0                                             # 8BC8
        a = (((r8A + 0xC800) & M) & 0xFE00) >> 3           # 8BCA-8BD3
        if a >= 0x1100:                                    # 8BD4
            a = 0x1100 if a < 0x1900 else 0                # 8BD9-8BE3
            t("rowclamp")
        r94 = a | ((r88 >> 9) & 0x3F)                      # 8BE6-8BF1
        c = (r88 >> 6) & 7                                 # 8BF5-8BFD
        goto = None
        # first probe, 8-bit
        s = map_byte(mem, (0x40 + r94) & 0xFFFFFF) & 0xF8  # 8BFF-8C0C
        if s and rb(0x819908 + (s | c)):                   # 8C0E-8C14
            goto = "HIT"
        else:
            c2 = c + 5                                     # 8C16-8C19
            x = r94
            if c2 & 8:                                     # 8C1B-8C21
                c2 &= 7
                x = (x + 1) & M
            s = map_byte(mem, 0x41 + x) & 0xF8             # 8C24-8C2A
            if s and rb(0x819908 + (s | c2)):              # 8C2C-8C34
                goto = "HIT"
        push = None
        if goto is None:
            m = cols906f(mem, r94, c)                      # 8C36-8C3D
            rC0 = m
            rr = (r8A >> 6) & 7                            # 8C3F-8C47
            a = rw(0x819302 + rr) & m                      # 8C48-8C4B
            if a == 0:
                goto = "FLOOR"                             # 8C4D-8C4F
            elif a < 0x80:                                 # 8C52-8C58
                push = (a, 0)
                t("ceil0")
            else:
                goto = "HIT"
        if goto == "HIT":                                  # 8C5A
            t("hit")
            m = cols906f(mem, (r94 + 0x40) & M, c)         # 8C5C-8C69
            if m:
                push = (m, 8)
            else:
                m = cols906f(mem, (r94 + 0x80) & M, c)     # 8C6E-8C7B
                if m:
                    push = (m, 0x10)
                else:
                    push = (None, 8)                       # 8C80
        wall = False
        if push is not None:
            m, k = push
            if m is None:
                v = 8                                      # 8C80-8C83
            else:
                v = (k + 1 + rw(0x8191E2 + m)) & M         # 8C85-8C88
            X = v                                          # 8C8B
            if (v >> 8) >> 2:
                t("junk%d" % k)
            r80 = ((r8A & 0xFE00) + (swap(v) >> 2)) & M    # 8C8C-8C99
            dx = (r88 - r8C) & M                           # 8C9B-8CA0
            if dx & 0x8000:
                dx = (-dx) & M                             # 8CA2-8CA5
            r82 = dx >> 1                                  # 8CA6-8CA7
            a = r8A if r8A >= r8E else r8E                 # 8CA9-8CAF
            a = (a + r82 - r80) & M                        # 8CB1-8CB5
            if (a ^ 0x8000) < 0x7F80:                      # 8CB7-8CBD
                wall = True
                t("wall_ceil")
            else:
                r8A = r80                                  # 8CC2-8CC4
                r94 = (r94 + ((X & 0xF8) << 3)) & M        # 8CC6-8CD0
                CA |= 0x4000                               # 8CD2-8CD7
                t("ceil")
        done = False
        if not wall:
            # ---- FLOOR 8CD9
            rCC = r8A                                      # 8CDB-8CDD
            if ((r8A - 0x3800) & M) >= 0x8800:             # 8CDF-8CE6
                rCC = 0                                    # 8CE8
                t("cc0")
            step = None
            for off, yy in ((0x80, 0x10), (0xC0, 0x18)):   # 8CF4-8D1A
                x = (r94 + off) & M
                rC0 = x
                m = cols906f(mem, x, c)
                if m:
                    step = (m, yy)
                    break
            if step is None:
                x = (r94 + 0x100) & M                      # 8D1C-8D23
                rC0 = x
                m = cols906f(mem, x, c)                    # 8D25
                if m == 0:
                    done = True                            # 8D28-8D2A
                    t("nofloor")
                else:
                    rr2 = (rCC >> 6) & 7                   # 8D2F-8D37
                    a = rw(0x8190DA + rr2) & m             # 8D39-8D3D
                    if a == 0:
                        done = True                        # 8D41
                        t("nofloor90DA")
                    else:
                        step = (a, 0x20)                   # 8D44
            if not done:
                m, yy = step
                xx = m & 0xFF                              # 8D47-8D4C
                rr2 = (rCC >> 6) & 7                       # 8D4D-8D55
                e = (((yy + rw(0x8190E2 + xx)) & 0xFF) - rr2) & M   # 8D57-8D62
                if e > 0x1B:                               # 8D64-8D6C (borrow)
                    done = True
                    t("floorfar")
                else:
                    r80 = (r8A - (((0x1B - e) & 0xFF) << 6)) & M    # 8D6F-8D7C
                    if ((r80 ^ r8A) & 0xFFC0) and (CA & 0x4000):    # 8D7E-8D8C
                        wall = True
                        t("wall_stepceil")
                    else:
                        dx = (r88 - r8C) & M               # 8D8E-8D98
                        if dx & 0x8000:
                            dx = (-dx) & M
                        r82 = dx >> 1                      # 8D99-8D9A
                        a = r8A if r8A < r8E else r8E      # 8D9C-8DA2
                        a = (a - r82 - r80) & M            # 8DA4-8DA8
                        if (a ^ 0x8000) >= 0x80C0:         # 8DAA-8DB0
                            wall = True
                            t("wall_step")
                if not done and not wall:
                    r8A = r80                              # 8DCD-8DCF
                    tt = (r80 + 0xC6C0) & M                # 8DD1-8DD2
                    if tt >= 0x8000:                       # 8DD5-8DE2
                        tt = 0 if (tt & 0x4000) else 0x7FC0
                        t("tclamp")
                    q82 = (tt & 0x7E00) >> 2               # 8DE5-8DEB
                    X = ((((r88 & 0x7E00) >> 8) | q82) >> 1)   # 8DED-8DF6
                    b80 = map_byte(mem, 0x100 + X)         # 8DF7-8DFB
                    b81 = map_byte(mem, 0x101 + X)
                    b82 = map_byte(mem, 0x102 + X)         # 8DFD-8E01
                    b84 = (tt >> 6) & 7                    # 8E03-8E0A
                    cc = c                                 # 8E0C-8E14
                    b85 = b86 = b87 = 0                    # 8E15-8E17
                    # 8-bit part 8E19-8E77
                    b83 = 0
                    s = b80 & 0xF8
                    if s:
                        y = s | b84
                        if rb(0x8199C8 + y) & rb(0x818DB5 + cc):
                            b85 = y
                            b83 = b80 & 7
                    s = b81 & 0xF8
                    if s:
                        y = s | b84
                        if rb(0x8199C8 + y) & rb(0x818DBD + cc):
                            b86 = y
                            k = b81 & 7
                            if k >= b83:
                                b83 = k
                    s = b82 & 0xF8
                    if s:
                        y = s | b84
                        if rb(0x8199C8 + y) & rb(0x818DC5 + cc):
                            b87 = y
                            k = b82 & 7
                            if k >= b83:
                                b83 = k
                    CA = (CA & 0x00FF) | ((((CA >> 8) | b83 | 0x80) & 0xFF) << 8)  # 8E71-8E77
                    CA &= ~0x00C0 & M                      # 8E7B-8E7E
                    lo = CA & 0xFF
                    if c >= 2:                             # 8E8E-8E9F
                        lo |= rb(0x8192E2 + ((b86 >> 3) & 0x1F)) & 0x60
                    lo |= rb(0x8192E2 + ((b85 >> 3) & 0x1F)) & 0x60   # 8EA1-8EAE
                    a = c + 7                              # 8EB0-8EB3
                    if a & 8:                              # 8EB5-8EBD
                        b85, b86 = b86, b87
                        a &= 7
                    if a >= 2:                             # 8EBF-8ED0
                        lo |= rb(0x8192E2 + ((b86 >> 3) & 0x1F)) & 0x90
                    lo |= rb(0x8192E2 + ((b85 >> 3) & 0x1F)) & 0x90   # 8ED2-8EDF
                    lo &= ~((((lo << 2) & 0xC0) | 0x30)) & 0xFF        # 8EE1-8EE9
                    CA = (CA & 0xFF00) | lo
                    t("floor")
                    # head re-check 8EED-8F29
                    q94 = ((((r8A - 0x3800) & M) & 0xFE00) >> 3)
                    x = q94 | ((r88 >> 9) & 0x3F)
                    m = cols906f(mem, x, c)
                    if m and (rw(0x819302 + ((r8A >> 6) & 7)) & m):
                        wall = True
                        t("wall_head")
                    else:
                        sl = CA & 0x00C0                   # 8F2C-8F3F
                        if sl == 0:
                            done = True
                        elif sl == 0xC0:                   # 8F42-8F47, 8FCB
                            CA &= ~0xC0 & M
                            done = True
                            t("bothslopes")
                        else:
                            X = rC0                        # 8F4A
                            q = 7 + c                      # 8F4C-8F5A (AND #2 is always 0)
                            if q >= 8:                     # 8F5C-8F62
                                X = (X + 1) & M
                                q &= 7
                            m = rw(0x819908 + ((map_word(mem, 0x7E4000, X) & 0xF8) | q)) & 0xFF
                            yy = 0                         # 8F67-8F7A
                            if m == 0:
                                m = rw(0x819908 + ((map_word(mem, 0x7E4040, X) & 0xF8) | q)) & 0xFF
                                if m == 0:                 # 8F7C-8F8C
                                    a2 = 0x80              # 8FC4-8FC7
                                    t("center_empty")
                                    done = True
                                else:
                                    yy = 8                 # 8F8E
                            if not done:
                                rowf = (((r8A << 2) & M) >> 8) + 0x1B   # 8F91-8F98
                                rowf &= 7                  # 8F9B
                                e = (((yy + rw(0x8190E2 + m)) & 0xFF) - rowf) & M  # 8FA0-8FA9
                                if e >= 3:                 # 8FAB-8FB0
                                    e = 3
                                a2 = e << 6                # 8FB3-8FB6
                                if a2 < 0x80:              # 8FB8-8FC2
                                    CA &= ~0xC0 & M
                                t("center")
                                done = True
                    done = True if not wall else False
            # end floor
        if wall:
            # ---- WALL 9004
            yv = 0
            L = (((r88 - 0xC0) & M) & 0xFE00) | 0xBF       # 9006-9015
            if not (L & 0x8000):                           # 9017
                if ((L + 0x80) & M) >= r8C:                # 9019-901F
                    yv += 2
            R = ((r88 + 0x200) & M) & 0xFE00               # 9023-902C
            if R < 0x7C80:                                 # 902E-9031
                if ((R - 0x81) & M) < r8C:                 # 9033-9039
                    yv += 1
            if yv == 0:                                    # 903C-903F, 8FFA
                CA |= 1
                t("stuck")
                break
            if yv == 3:
                t("both_cand")
            right = (yv == 1) or (yv == 3 and (a8 & 0x8000))   # 9041-904B
            if right:
                CA = (CA & 0x0FFC) | 0x2000                # 905E-9066
                r88 = R
                t("pushR")
            else:
                CA = (CA & 0x0FFC) | 0x1000                # 904D-9055
                r88 = L
                t("pushL")
            if passes > 50:
                raise RuntimeError("loop")
            continue
        break
    # ---- DONE 8FD0
    if not (CA & 1):
        if not (CA & 0x8000):
            a2 = 0x40                                      # 8FDE-8FE1
        a4 = (r88 + 0x1C0) & M                             # 8FE3-8FE9
        a6 = (r8A + 0x340 + a2) & M                        # 8FEB-8FF4
    d.update(CA=CA & M, A2=a2, A4=a4, A6=a6, passes=passes, path=t.tags)
    return d


# ---------------------------------------------------------------- 81:89C0
def body89c0(mem, a2, a4, a6):
    r8E = (a6 - 0x4380 - a2) & M                           # 89C5-89CE
    a = (r8E & 0xFE00) >> 3                                # 89D0-89D5
    if a >= 0x1000:                                        # 89D6-89E5
        r8E = 0
        a = 0xFF00 if a >= 0x1800 else 0x1000
    r82 = a
    r8C = (a4 - 0x1C0) & M                                 # 89EA-89F0
    if r8C >= 0x7CC0:                                      # 89F2-89F5
        return 0xFFFF
    r82 |= (r8C >> 9) & 0x3F                               # 89F7-89FE
    X4 = (r8E & 0x1C0) >> 4                                # 8A00-8A09
    m84, m85, m86 = rb(0x818B4C + X4), rb(0x818B4D + X4), rb(0x818B4E + X4)
    c = (r8C >> 6) & 7                                     # 8A14-8A1C
    masks = (m86, 0xFF, 0xFF, m85, m84)

    def column_pass(x, ca, cb):
        for k in range(5):
            s = mem(0x7E4100 + x + 0x40 * k) & 0xF8        # 24-bit add
            v = rb(0x819908 + s + ca) | rb(0x819908 + s + cb)
            if v & masks[k]:
                return True
        return False

    x = r82
    if column_pass(x, c, 7):                               # 8A2A-8A7C
        return 0xFFFF
    x += 1                                                 # 8A7E
    a = c + 5                                              # 8A81-8A86
    if a >= 8:                                             # 8A89
        if column_pass(x, 0, 7):                           # 8A92-8AE1
            return 0xFFFF
        a &= 7                                             # 8AE5-8AE7
        x += 1                                             # 8AEA
    if column_pass(x, a, 0):                               # 8AEB-8B40
        return 0xFFFF
    return 0                                               # 8B42-8B48


# ---------------------------------------------------------------- queries
def q8800(mem, x, y, which):
    """81:8800 / 81:8858 / 81:88A6 / 81:88CF / 81:8924.  Returns (A, X, Y)."""
    if which in ("8800", "8858"):
        yy = y
        if yy >= 0x200:                                    # 8805-8814
            yy = 0xFFFF if (yy & 0x8000) else 0x0200
        yy = (yy + 0x20) & M                               # 8815-8816
        rin = yy & 7
        rowoff = ((yy & 0xFFF8) << 3) & M
        idx = ((x & 0x1F8) >> 3) | rowoff                  # 8826-8834
        w = mem(0x7E4000 + idx) | (mem(0x7E4000 + idx + 1) << 8)
        a = rb(0x8199C8 + ((w & 0xF8) | rin)) & rb(0x818850 + (x & 7))
        if which == "8800":
            return a, x, y
        return a, w, rin
    if which == "88A6":
        yy = y
        if yy >= 0x200:                                    # 88A9-88B2
            yy = 0 if (yy & 0x8000) else 0xFFFF
        rowoff = ((yy & 0x1F8) << 3) & M                   # 88B5-88BA
        idx = ((x & 0x1F8) >> 3) | rowoff
        return mem(0x7E4100 + idx), idx, rowoff
    if which in ("88CF", "8924"):
        if which == "8924":
            x = (x - 0x1C0) & M                            # 8929-892E
        tt = (y - 0x4000) & M                              # 88D1-88D3
        if tt >= 0x8000:
            tt = 0 if (tt & 0x4000) else 0x7FC0            # 88D6-88E3
        rin = (tt >> 6) & 7
        rowoff = (tt & 0x7E00) >> 2
        c = (x >> 6) & 7
        idx = (((x & 0x7E00) >> 8) | rowoff) >> 1
        if which == "88CF":
            cell = mem(0x7E4100 + idx)
            a = rb(0x8199C8 + ((cell & 0xF8) | rin)) & rb(0x818850 + c)
            return a, cell, rin
        a = 0
        for k, tab in ((0, 0x8189A8), (1, 0x8189B0), (2, 0x8189B8)):
            cell = mem(0x7E4100 + idx + k)
            a |= rb(0x8199C8 + ((cell & 0xF8) | rin)) & rb(tab + c)
        return a, None, rin
    raise ValueError(which)
