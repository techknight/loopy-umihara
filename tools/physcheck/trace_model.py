#!/usr/bin/env python3
# Umihara Kawase for the Casio Loopy
# Copyright (C) 2026 Derek Quenneville
# SPDX-License-Identifier: GPL-2.0-or-later
"""Python model of 80:DD35 (cross product) and 80:DDE9 (segment trace),
written from the pseudo-code in docs/physics.md §5 "Cross product 80:DD35"
and "Segment trace 80:DDE9" (not from the interpreter); checked against the
ROM code by trace_check.py. ROM tables come from the image passed in.

State: `w` = WRAM bytearray (bank $7E at 0..$FFFF; DP = w[0..$FF] since D=0),
`rom` = LoROM image.  Only what the pseudo-code says is modelled.
"""


def romb(rom, a24):
    return rom[((a24 >> 16) & 0x7F) * 0x8000 + (a24 & 0xFFFF) - 0x8000]


class Model:
    def __init__(self, rom, w):
        self.rom = rom
        self.w = w

    # ---- DP helpers (D = 0)
    def g8(self, a):
        return self.w[a]

    def g16(self, a):
        return self.w[a] | (self.w[a + 1] << 8)

    def s8(self, a, v):
        self.w[a] = v & 0xFF

    def s16(self, a, v):
        self.w[a] = v & 0xFF
        self.w[a + 1] = (v >> 8) & 0xFF

    def T(self, a16):
        """ROM byte in bank $80."""
        return romb(self.rom, 0x800000 | a16)

    # ---- cell byte for cell index c (16-bit), 80:E29E-E2AA / 80:E300-E30C
    def cell(self, c):
        hi = c >> 8
        if hi < 0x10:
            return self.w[0x4100 + c]
        if hi < 0x90:
            return self.w[0x5100 + (c & 0x3F)]
        return self.w[0x40C0 + (c & 0x3F)]

    # ---- 80:E29E: load the 8 column masks of cell $82 into $F8-$FF
    def e29e(self, B):
        v = self.cell(self.g16(0x82))
        self.s8(0x80, v)
        self.s8(0x81, B)
        if v & 0xF8:
            base = 0x819908 + (v & 0xF8)
            for i in range(8):
                self.w[0xF8 + i] = romb(self.rom, base + i)
        else:
            for i in range(8):
                self.w[0xF8 + i] = 0

    # ---- 80:E300: $81 = column mask of cell $82 at column $80
    def e300(self):
        v = self.cell(self.g16(0x82))
        if v & 0xF8:
            self.s8(0x81, romb(self.rom, 0x819908 + ((v & 0xF8) | self.g8(0x80))))
        else:
            self.s8(0x81, 0)

    # ---- 80:E259: report the blocking pixel
    def blocked(self, rb, col):
        row = rb.bit_length() - 1
        c = self.g16(0x82)
        self.s16(0xC2, ((c & 0xFFC0) >> 3) | row)
        self.s16(0xC0, ((c & 0x3F) << 3) | col)
        return 1, "00"

    # ---- 80:DDE9
    def dde9(self):
        x0, y0 = self.g16(0x88), self.g16(0x8A)
        x1, y1 = self.g16(0x8C), self.g16(0x8E)
        if y0 >= 0x200 and y1 >= 0x200:
            return 0, "00"
        o = 0
        dx = (x1 - x0) & 0xFFFF
        if dx & 0x8000:
            dx = (-dx) & 0xFFFF
            o += 1
        dy = (y1 - y0) & 0xFFFF
        if dy & 0x8000:
            dy = (-dy) & 0xFFFF
            o += 2
        self.s16(0x84, dx)
        self.s16(0x86, dy)
        self.s16(0xC8, o * 2)
        c = ((x0 >> 3) & 0x3F) | ((y0 << 3) & 0xFFC0)
        self.s16(0x82, c)
        self.e29e(c >> 8)
        cx, cy = x0 & 7, y0 & 7
        if dx == 0:
            if o & 2:
                return self.vert_up(cx, cy)
            return self.vert_down(cx, cy)
        if dy == 0:
            return self.horiz(cx, cy, -1 if o & 1 else 1)
        return self.octant(cx, cy, -1 if o & 1 else 1, -1 if o & 2 else 1)

    # x stepping shared by octants and horizontal
    def xs_init(self, cx, sx):
        return (0xF8 | cx) if sx > 0 else cx + 1

    def colmask(self, X, sx):
        return self.w[X] if sx > 0 else self.w[0xF7 + X]

    def xstep(self, X, sx, B):
        """returns new X; reloads masks on a cell change (E29E with B)."""
        if sx > 0:
            X = (X + 1) & 0xFF
            if X == 0:
                self.s8(0x82, self.g8(0x82) + 1)
                self.e29e(B)
                X = 0xF8
        else:
            X = (X - 1) & 0xFF
            if X == 0:
                self.s8(0x82, self.g8(0x82) - 1)
                self.e29e(B)
                X = 8
        return X

    def ystep(self, rb, sy, B):
        if sy > 0:
            rb <<= 1
            if rb == 0x100:
                self.s16(0x82, self.g16(0x82) + 0x40)
                self.e29e(B)
                rb = 0x01
        else:
            rb >>= 1
            if rb == 0:
                self.s16(0x82, self.g16(0x82) - 0x40)
                self.e29e(B)
                rb = 0x80
        return rb

    def xcol(self, X, sx):
        return (X & 7) if sx > 0 else (X - 1) & 7

    def horiz(self, cx, cy, sx):
        X = self.xs_init(cx, sx)
        rb = 1 << cy
        n = ((self.g16(0x84) & 0xFF) + 1) & 0xFF
        while True:
            if self.colmask(X, sx) & rb:
                return self.blocked(rb, self.xcol(X, sx))
            n = (n - 1) & 0xFF
            if n == 0:
                return 0, "11"
            X = self.xstep(X, sx, 0)

    def octant(self, cx, cy, sx, sy):
        X = self.xs_init(cx, sx)
        dxl = self.g8(0x84)
        dyl = self.g8(0x86)
        rb = 1 << cy
        if self.g16(0x84) >= self.g16(0x86):
            err = dxl >> 1
            n = (dxl + 1) & 0xFF
            while True:
                if self.colmask(X, sx) & rb:
                    return self.blocked(rb, self.xcol(X, sx))
                n = (n - 1) & 0xFF
                if n == 0:
                    return 0, "11"
                X = self.xstep(X, sx, err)
                e = err - dyl
                if e < 0:
                    err = (e + dxl) & 0xFF
                    rb = self.ystep(rb, sy, err)
                else:
                    err = e
        else:
            err = dyl >> 1
            n = (dyl + 1) & 0xFF
            self.s8(0x84, dxl - 1)
            dxm1 = self.g8(0x84)
            while True:
                if self.colmask(X, sx) & rb:
                    return self.blocked(rb, self.xcol(X, sx))
                n = (n - 1) & 0xFF
                if n == 0:
                    return 0, "11"
                rb = self.ystep(rb, sy, err)
                e = err - dxm1 - 1
                if e < 0:
                    err = ((e & 0xFF) + dyl) & 0xFF
                    X = self.xstep(X, sx, rb)
                else:
                    err = e

    def vert_down(self, cx, cy):
        self.s8(0x80, cx)
        self.s8(0x81, self.w[0xF8 + cx])
        t = (cy + self.g8(0x86)) & 0xFF
        Y = (t - 7) & 0xFF
        a = self.T(0xE0EF + cy)
        if t >= 7:
            if a & self.g8(0x81):
                return self.vblock_down(a & self.g8(0x81))
            while True:
                self.s16(0x82, self.g16(0x82) + 0x40)
                self.e300()
                more = Y >= 8
                Y = (Y - 8) & 0xFF
                if more:
                    if self.g8(0x81):
                        return self.vblock_down(self.g8(0x81))
                    continue
                a = 0xFF
                break
        a &= self.T(0xDFFF + Y)
        a &= self.g8(0x81)
        if a:
            return self.vblock_down(a)
        return 0, "11"

    def vblock_down(self, m):
        self.s8(0x81, 0)
        c = self.g16(0x82)
        k = 0
        while k < 7 and not (m >> k) & 1:
            k += 1
        self.s16(0xC2, ((c & 0xFFC0) >> 3) + k)
        self.s16(0xC0, ((c & 0x3F) << 3) | self.g8(0x80))
        return 1, "00"

    def vert_up(self, cx, cy):
        self.s8(0x80, cx)
        self.s8(0x81, self.w[0xF8 + cx])
        t = ((cy ^ 7) + self.g8(0x86)) & 0xFF
        Y = (t - 7) & 0xFF
        a = self.T(0xE17A + cy)
        if t >= 7:
            if a & self.g8(0x81):
                return self.vblock_up(a & self.g8(0x81))
            while True:
                self.s16(0x82, self.g16(0x82) - 0x40)
                self.e300()
                more = Y >= 8
                Y = (Y - 8) & 0xFF
                if more:
                    if self.g8(0x81):
                        return self.vblock_up(self.g8(0x81))
                    continue
                a = 0xFF
                break
        a &= self.T(0xE08A + Y)
        a &= self.g8(0x81)
        if a:
            return self.vblock_up(a)
        return 0, "11"

    def vblock_up(self, m):
        self.s8(0x81, 0)
        c = self.g16(0x82)
        k = 7
        while k > 1 and not (m >> k) & 1:
            k -= 1
        if not (m >> k) & 1:
            k = 0
        self.s16(0xC2, ((c | 0x3F) >> 3) - (7 - k))
        self.s16(0xC0, ((c & 0x3F) << 3) | self.g8(0x80))
        return 1, "00"

    # ---- 80:DD35 cross product
    def dd35(self):
        w = self.w
        cxp = self.g16(0xC0)
        cyp = self.g16(0xC2)
        if cxp >= 0x200:
            colx = 0 if cxp & 0x8000 else 0x1FF
        else:
            colx = cxp
        self.s16(0x80, colx >> 3)
        if cyp >= 0x200:
            ry = 0 if cyp & 0x8000 else 0xFFFF
        else:
            ry = cyp
        idx = ((ry & 0x1F8) << 3) | self.g16(0x80)
        v = w[0x4100 + idx]
        if v >= 8:
            k = v & 7
            c4 = (cyp - (w[0x440 + 2 * k] | (w[0x441 + 2 * k] << 8))) & 0xFFFF
        else:
            c4 = cyp
        self.s16(0xC4, c4)

        def g(a):
            return w[a] | (w[a + 1] << 8)

        def mag(v):
            v &= 0xFFFF
            if v & 0x8000:
                return (-v) & 0xFFFF, 1
            return v, 0

        a, sa = mag(g(0x516) - g(0x506))
        b, sb = mag(cxp - g(0x504))
        p1 = (a & 0xFF) * (b & 0xFF)
        if sa ^ sb:
            p1 = (-p1) & 0xFFFF
        self.s16(0x80, p1)
        a, sa = mag(g(0x514) - g(0x504))
        b, sb = mag(c4 - g(0x506))
        p2 = (a & 0xFF) * (b & 0xFF)
        if sa ^ sb:
            p2 = (-p2) & 0xFFFF
        return (p2 - p1) & 0xFFFF
