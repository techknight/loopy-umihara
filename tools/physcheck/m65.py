#!/usr/bin/env python3
# Umihara Kawase for the Casio Loopy
# Copyright (C) 2026 Derek Quenneville
# SPDX-License-Identifier: GPL-2.0-or-later
"""Minimal 65816 interpreter (native mode, binary arithmetic) covering the
opcodes used by 80:DD35-80:E31F.  Runs the ROM's own code (read from the
user's image at run time through tools/sfc.py) against a synthetic WRAM so a
Python model of the routines can be checked bit for bit. Used by the checks
of docs/physics.md §5 "Census coverage and checks" (trace_check.py,
trace_edges.py, trace_e17a.py).

Memory: banks $7E/$7F = WRAM; banks $00-$3F/$80-$BF: $0000-$1FFF = WRAM
mirror, $4202/$4203 multiplier, $4216/$4217 product, $8000+ = LoROM.
"""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from romutil import rom as _romdata  # noqa: E402


def load_rom():
    return _romdata()


class Unimpl(Exception):
    pass


class CPU:
    def __init__(self, rom):
        self.rom = rom
        self.wram = bytearray(0x20000)
        self.A = 0      # full 16-bit C
        self.X = 0
        self.Y = 0
        self.S = 0x1FF0
        self.D = 0
        self.DBR = 0x80
        self.PBR = 0x80
        self.PC = 0
        self.N = self.V = self.Z = self.C = 0
        self.M = 1
        self.XF = 1
        self.wrmpya = 0
        self.product = 0
        self.steps = 0

    # ---------------------------------------------------------------- memory
    def rd(self, a24):
        bank = (a24 >> 16) & 0xFF
        addr = a24 & 0xFFFF
        if bank in (0x7E, 0x7F):
            return self.wram[((bank - 0x7E) << 16) | addr]
        if (bank & 0x7F) < 0x40:
            if addr < 0x2000:
                return self.wram[addr]
            if addr == 0x4216:
                return self.product & 0xFF
            if addr == 0x4217:
                return self.product >> 8
            if addr >= 0x8000:
                return self.rom[(bank & 0x7F) * 0x8000 + addr - 0x8000]
        if (bank & 0x7F) >= 0x40 and addr >= 0x8000:
            return self.rom[(bank & 0x7F) * 0x8000 + addr - 0x8000]
        raise Unimpl("read %06X" % a24)

    def wr(self, a24, v):
        bank = (a24 >> 16) & 0xFF
        addr = a24 & 0xFFFF
        v &= 0xFF
        if bank in (0x7E, 0x7F):
            self.wram[((bank - 0x7E) << 16) | addr] = v
            return
        if (bank & 0x7F) < 0x40:
            if addr < 0x2000:
                self.wram[addr] = v
                return
            if addr == 0x4202:
                self.wrmpya = v
                return
            if addr == 0x4203:
                self.product = self.wrmpya * v
                return
            if addr in (0x4204, 0x4205, 0x4206):
                return
        raise Unimpl("write %06X" % a24)

    def rd16(self, a24):
        return self.rd(a24) | (self.rd((a24 & 0xFF0000) | ((a24 + 1) & 0xFFFF)) << 8)

    def rdw(self, a24, wide):
        return self.rd16(a24) if wide else self.rd(a24)

    def wrw(self, a24, v, wide):
        self.wr(a24, v & 0xFF)
        if wide:
            self.wr((a24 & 0xFF0000) | ((a24 + 1) & 0xFFFF), v >> 8)

    # ---------------------------------------------------------------- fetch
    def f8(self):
        v = self.rd((self.PBR << 16) | self.PC)
        self.PC = (self.PC + 1) & 0xFFFF
        return v

    def f16(self):
        lo = self.f8()
        return lo | (self.f8() << 8)

    # ---------------------------------------------------------------- helpers
    def mw(self):
        return self.M == 0

    def xw(self):
        return self.XF == 0

    def getA(self):
        return self.A if self.mw() else self.A & 0xFF

    def setA(self, v):
        if self.mw():
            self.A = v & 0xFFFF
        else:
            self.A = (self.A & 0xFF00) | (v & 0xFF)

    def nz(self, v, wide):
        if wide:
            v &= 0xFFFF
            self.N = v >> 15
        else:
            v &= 0xFF
            self.N = v >> 7
        self.Z = int(v == 0)

    def setidx(self, name, v):
        v &= 0xFFFF if self.xw() else 0xFF
        setattr(self, name, v)
        self.nz(v, self.xw())

    def push8(self, v):
        self.wr(self.S, v)
        self.S = (self.S - 1) & 0xFFFF

    def pull8(self):
        self.S = (self.S + 1) & 0xFFFF
        return self.rd(self.S)

    def dp(self, o):
        return (self.D + o) & 0xFFFF

    def adc(self, m):
        wide = self.mw()
        a = self.getA()
        mask = 0xFFFF if wide else 0xFF
        sign = 0x8000 if wide else 0x80
        r = a + m + self.C
        self.C = int(r > mask)
        self.V = int(bool(~(a ^ m) & (a ^ r) & sign))
        self.setA(r)
        self.nz(r, wide)

    def sbc(self, m):
        wide = self.mw()
        a = self.getA()
        mask = 0xFFFF if wide else 0xFF
        sign = 0x8000 if wide else 0x80
        r = a - m - (1 - self.C)
        self.C = int(r >= 0)
        r &= mask
        self.V = int(bool((a ^ m) & (a ^ r) & sign))
        self.setA(r)
        self.nz(r, wide)

    def cmp(self, reg, m, wide):
        mask = 0xFFFF if wide else 0xFF
        r = (reg - m) & mask
        self.C = int(reg >= m)
        self.nz(r, wide)

    def branch(self, cond):
        d = self.f8()
        if d & 0x80:
            d -= 0x100
        if cond:
            self.PC = (self.PC + d) & 0xFFFF

    def imm(self, wide):
        return self.f16() if wide else self.f8()

    # ---------------------------------------------------------------- run
    def call(self, pc, max_steps=200000):
        """JSR to pc from a sentinel and run until it returns."""
        self.PBR = 0x80
        sentinel = 0xFFFE
        self.push8(sentinel >> 8)
        self.push8(sentinel & 0xFF)
        self.PC = pc
        n = 0
        while True:
            if self.PC == ((sentinel + 1) & 0xFFFF):
                return
            self.step()
            n += 1
            if n > max_steps:
                raise RuntimeError("runaway")

    covered = set()

    def step(self):
        CPU.covered.add(self.PC)
        op = self.f8()
        mwide = self.mw()
        xwide = self.xw()
        DB = self.DBR << 16
        if op == 0x04:      # TSB dp
            a = self.dp(self.f8())
            m = self.rdw(a, mwide)
            acc = self.getA()
            self.Z = int((acc & m) == 0)
            self.wrw(a, m | acc, mwide)
        elif op == 0x05:    # ORA dp
            r = self.getA() | self.rdw(self.dp(self.f8()), mwide)
            self.setA(r)
            self.nz(r, mwide)
        elif op == 0x09:    # ORA #
            r = self.getA() | self.imm(mwide)
            self.setA(r)
            self.nz(r, mwide)
        elif op == 0x0A:    # ASL A
            a = self.getA()
            self.C = (a >> (15 if mwide else 7)) & 1
            r = a << 1
            self.setA(r)
            self.nz(r, mwide)
        elif op == 0x10:
            self.branch(self.N == 0)
        elif op == 0x18:
            self.C = 0
        elif op == 0x1A:    # INC A
            r = self.getA() + 1
            self.setA(r)
            self.nz(r, mwide)
        elif op == 0x20:    # JSR abs
            t = self.f16()
            ret = (self.PC - 1) & 0xFFFF
            self.push8(ret >> 8)
            self.push8(ret & 0xFF)
            self.PC = t
        elif op == 0x25:    # AND dp
            r = self.getA() & self.rdw(self.dp(self.f8()), mwide)
            self.setA(r)
            self.nz(r, mwide)
        elif op == 0x29:    # AND #
            r = self.getA() & self.imm(mwide)
            self.setA(r)
            self.nz(r, mwide)
        elif op == 0x30:
            self.branch(self.N == 1)
        elif op == 0x34:    # BIT dp,X
            a = (self.D + self.f8() + self.X) & 0xFFFF
            m = self.rdw(a, mwide)
            self.Z = int((self.getA() & m) == 0)
            if mwide:
                self.N, self.V = (m >> 15) & 1, (m >> 14) & 1
            else:
                self.N, self.V = (m >> 7) & 1, (m >> 6) & 1
        elif op == 0x38:
            self.C = 1
        elif op == 0x39:    # AND abs,Y
            a = (DB | self.f16()) + self.Y
            r = self.getA() & self.rdw(a, mwide)
            self.setA(r)
            self.nz(r, mwide)
        elif op == 0x48:    # PHA
            if mwide:
                self.push8(self.A >> 8)
            self.push8(self.A & 0xFF)
        elif op == 0x49:    # EOR #
            r = self.getA() ^ self.imm(mwide)
            self.setA(r)
            self.nz(r, mwide)
        elif op == 0x4A:    # LSR A
            a = self.getA()
            self.C = a & 1
            r = a >> 1
            self.setA(r)
            self.nz(r, mwide)
        elif op == 0x4C:
            self.PC = self.f16()
        elif op == 0x5B:    # TCD
            self.D = self.A
            self.nz(self.A, True)
        elif op == 0x60:    # RTS
            lo = self.pull8()
            hi = self.pull8()
            self.PC = (((hi << 8) | lo) + 1) & 0xFFFF
        elif op == 0x64:    # STZ dp
            self.wrw(self.dp(self.f8()), 0, mwide)
        elif op == 0x65:    # ADC dp
            self.adc(self.rdw(self.dp(self.f8()), mwide))
        elif op == 0x68:    # PLA
            lo = self.pull8()
            if mwide:
                v = lo | (self.pull8() << 8)
            else:
                v = lo
            self.setA(v)
            self.nz(v, mwide)
        elif op == 0x69:
            self.adc(self.imm(mwide))
        elif op == 0x7C:    # JMP (abs,X)
            t = (self.f16() + self.X) & 0xFFFF
            self.PC = self.rd16((self.PBR << 16) | t)
        elif op == 0x80:
            self.branch(True)
        elif op == 0x84:
            self.wrw(self.dp(self.f8()), self.Y, xwide)
        elif op == 0x85:
            self.wrw(self.dp(self.f8()), self.getA(), mwide)
        elif op == 0x86:
            self.wrw(self.dp(self.f8()), self.X, xwide)
        elif op == 0x88:
            self.setidx("Y", self.Y - 1)
        elif op == 0x89:    # BIT #
            self.Z = int((self.getA() & self.imm(mwide)) == 0)
        elif op == 0x8A:    # TXA
            self.setA(self.X)
            self.nz(self.getA(), mwide)
        elif op == 0x8D:    # STA abs
            self.wrw(DB | self.f16(), self.getA(), mwide)
        elif op == 0x90:
            self.branch(self.C == 0)
        elif op == 0x98:    # TYA
            self.setA(self.Y)
            self.nz(self.getA(), mwide)
        elif op == 0xA0:
            self.setidx("Y", self.imm(xwide))
        elif op == 0xA2:
            self.setidx("X", self.imm(xwide))
        elif op == 0xA4:
            self.setidx("Y", self.rdw(self.dp(self.f8()), xwide))
        elif op == 0xA5:
            v = self.rdw(self.dp(self.f8()), mwide)
            self.setA(v)
            self.nz(v, mwide)
        elif op == 0xA6:
            self.setidx("X", self.rdw(self.dp(self.f8()), xwide))
        elif op == 0xA8:    # TAY
            self.setidx("Y", self.A if xwide else self.A & 0xFF)
        elif op == 0xA9:
            v = self.imm(mwide)
            self.setA(v)
            self.nz(v, mwide)
        elif op == 0xAA:    # TAX
            self.setidx("X", self.A if xwide else self.A & 0xFF)
        elif op == 0xAD:
            v = self.rdw(DB | self.f16(), mwide)
            self.setA(v)
            self.nz(v, mwide)
        elif op == 0xB0:
            self.branch(self.C == 1)
        elif op == 0xB5:    # LDA dp,X
            v = self.rdw((self.D + self.f8() + self.X) & 0xFFFF, mwide)
            self.setA(v)
            self.nz(v, mwide)
        elif op == 0xB9:    # LDA abs,Y
            v = self.rdw((DB | self.f16()) + self.Y, mwide)
            self.setA(v)
            self.nz(v, mwide)
        elif op == 0xBB:    # TYX
            self.setidx("X", self.Y)
        elif op == 0xBD:    # LDA abs,X
            v = self.rdw((DB | self.f16()) + self.X, mwide)
            self.setA(v)
            self.nz(v, mwide)
        elif op == 0xBF:    # LDA long,X
            lo = self.f16()
            a = ((self.f8() << 16) | lo) + self.X
            v = self.rdw(a, mwide)
            self.setA(v)
            self.nz(v, mwide)
        elif op == 0xC2:    # REP
            p = self.f8()
            if p & 0x80: self.N = 0
            if p & 0x40: self.V = 0
            if p & 0x20: self.M = 0
            if p & 0x10: self.XF = 0
            if p & 0x02: self.Z = 0
            if p & 0x01: self.C = 0
        elif op == 0xE2:    # SEP
            p = self.f8()
            if p & 0x80: self.N = 1
            if p & 0x40: self.V = 1
            if p & 0x20: self.M = 1
            if p & 0x10:
                self.XF = 1
                self.X &= 0xFF
                self.Y &= 0xFF
            if p & 0x02: self.Z = 1
            if p & 0x01: self.C = 1
        elif op == 0xC6:    # DEC dp
            a = self.dp(self.f8())
            r = (self.rdw(a, mwide) - 1) & (0xFFFF if mwide else 0xFF)
            self.wrw(a, r, mwide)
            self.nz(r, mwide)
        elif op == 0xE6:    # INC dp
            a = self.dp(self.f8())
            r = (self.rdw(a, mwide) + 1) & (0xFFFF if mwide else 0xFF)
            self.wrw(a, r, mwide)
            self.nz(r, mwide)
        elif op == 0xC8:
            self.setidx("Y", self.Y + 1)
        elif op == 0xC9:
            self.cmp(self.getA(), self.imm(mwide), mwide)
        elif op == 0xC5:    # CMP dp
            self.cmp(self.getA(), self.rdw(self.dp(self.f8()), mwide), mwide)
        elif op == 0xCA:
            self.setidx("X", self.X - 1)
        elif op == 0xD0:
            self.branch(self.Z == 0)
        elif op == 0xDA:    # PHX
            if xwide:
                self.push8(self.X >> 8)
            self.push8(self.X & 0xFF)
        elif op == 0xE5:
            self.sbc(self.rdw(self.dp(self.f8()), mwide))
        elif op == 0xE8:
            self.setidx("X", self.X + 1)
        elif op == 0xE9:
            self.sbc(self.imm(mwide))
        elif op == 0xEA:
            pass
        elif op == 0xEB:    # XBA
            self.A = ((self.A & 0xFF) << 8) | (self.A >> 8)
            self.nz(self.A & 0xFF, False)
        elif op == 0xED:
            self.sbc(self.rdw(DB | self.f16(), mwide))
        elif op == 0xF0:
            self.branch(self.Z == 1)
        elif op == 0xFA:    # PLX
            lo = self.pull8()
            v = lo | (self.pull8() << 8) if xwide else lo
            self.setidx("X", v)
        elif op == 0xFD:    # SBC abs,X
            self.sbc(self.rdw((DB | self.f16()) + self.X, mwide))
        else:
            raise Unimpl("opcode %02X at %04X" % (op, (self.PC - 1) & 0xFFFF))
