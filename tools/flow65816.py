#!/usr/bin/env python3
# Umihara Kawase for the Casio Loopy
# Copyright (C) 2026 Derek Quenneville
# SPDX-License-Identifier: GPL-2.0-or-later
"""Flag liveness over the traced 65816 code, for tools/recomp65816.py.

For every translated instruction: which of the flag groups N/Z ("NZ"), C
and V may still be read by some later instruction before being
overwritten. The generator leaves out the computation of a flag group
nobody reads, which changes nothing the game can observe (the flags are
not memory; PHP and every exit the analysis cannot follow count as reads).

N and Z form one group because the translated code keeps them in one
value (src/snes/xlat.h NZ): an instruction that sets only one of them
(BIT #imm, TSB, TRB, REP/SEP naming one) has to read the group to keep
the other, so it counts as a read and a write.

Conservative exits, where all groups are taken as read:
  JSR/JSL (the callee may test the caller's flags), RTS/RTL/RTI (the caller
  may test the callee's), indirect jumps, BRK/COP/STP/WAI, the frame hook
  and replaced routines, and any successor that is not a translated
  instruction (it runs in the interpreter or another entry).
"""
import struct

import dis65816 as D

NZ, C, V = 1, 2, 4
ALL = NZ | C | V

BRANCH_READS = {"BPL": NZ, "BMI": NZ, "BNE": NZ, "BEQ": NZ, "BCC": C, "BCS": C, "BVC": V, "BVS": V}
EXIT_ALL = {"JSR", "JSL", "RTS", "RTL", "RTI", "BRK", "COP", "STP", "WAI"}

# mnemonic -> (reads, writes) for instructions whose effect does not depend
# on the operand or mode.
FIXED = {
    "LDA": (0, NZ), "LDX": (0, NZ), "LDY": (0, NZ),
    "AND": (0, NZ), "ORA": (0, NZ), "EOR": (0, NZ),
    "ADC": (C, NZ | C | V), "SBC": (C, NZ | C | V),
    "CMP": (0, NZ | C), "CPX": (0, NZ | C), "CPY": (0, NZ | C),
    "INC": (0, NZ), "DEC": (0, NZ), "INX": (0, NZ), "INY": (0, NZ),
    "DEX": (0, NZ), "DEY": (0, NZ),
    "TAX": (0, NZ), "TAY": (0, NZ), "TXA": (0, NZ), "TYA": (0, NZ),
    "TXY": (0, NZ), "TYX": (0, NZ), "TSX": (0, NZ), "TSC": (0, NZ),
    "TDC": (0, NZ), "TCD": (0, NZ), "XBA": (0, NZ),
    "PLA": (0, NZ), "PLX": (0, NZ), "PLY": (0, NZ), "PLB": (0, NZ), "PLD": (0, NZ),
    "ASL": (0, NZ | C), "LSR": (0, NZ | C),
    "ROL": (C, NZ | C), "ROR": (C, NZ | C),
    "TSB": (NZ, NZ), "TRB": (NZ, NZ),
    "CLC": (0, C), "SEC": (0, C), "CLV": (0, V),
    "XCE": (C, C),
    "PHP": (ALL, 0), "PLP": (0, ALL),
}


def effect(mn, mode, operand):
    """(reads, writes) of flag groups for one instruction."""
    if mn in BRANCH_READS:
        return BRANCH_READS[mn], 0
    if mn == "BIT":
        return (NZ, NZ) if mode == "immM" else (0, NZ | V)
    if mn in ("REP", "SEP"):
        p = operand[0]
        reads = writes = 0
        n, z = p & 0x80, p & 0x02
        if n and z:
            writes |= NZ
        elif n or z:
            reads |= NZ
            writes |= NZ
        if p & 0x01:
            writes |= C
        if p & 0x40:
            writes |= V
        return reads, writes
    return FIXED.get(mn, (0, 0))


class Liveness:
    """live_out[a]: flag groups that may be read after instruction a."""

    def __init__(self, rom, insts, extra_exits=(), read_all=()):
        # insts: normalised address -> (file offset, opcode, length)
        # extra_exits: instructions whose successors are not followed.
        # read_all: instructions before which every flag counts as read
        # (the frame hook, where the NMI pushes P; replaced routines).
        self.rom = rom
        self.insts = insts
        self.extra_exits = set(extra_exits)
        self.succ = {}
        self.eff = {}
        for a, (off, op, length) in insts.items():
            mn, mode = D.OPS[op]
            operand = rom[off + 1:off + length]
            reads, writes = effect(mn, mode, operand)
            if a in read_all:
                reads = ALL
            self.eff[a] = (reads, writes)
            self.succ[a] = self._successors(a, mn, mode, operand, length)
        self.live_out = self._solve()

    def _successors(self, a, mn, mode, operand, length):
        """List of successor addresses; None in the list means an exit where
        every flag counts as read."""
        bank = a & 0xFF0000
        nxt = bank | ((a + length) & 0xFFFF)
        if mn in EXIT_ALL or a in self.extra_exits:
            return [None]
        if mn in ("JMP", "JML"):
            if mode == "abs":
                return [bank | struct.unpack("<H", operand)[0]]
            if mode == "abl":
                return [(operand[0] | (operand[1] << 8) | (operand[2] << 16)) & 0x7FFFFF]
            return [None]
        if mn == "BRA":
            return [bank | ((a + length + struct.unpack("b", operand)[0]) & 0xFFFF)]
        if mn == "BRL":
            return [bank | ((a + length + struct.unpack("<h", operand)[0]) & 0xFFFF)]
        if mn in BRANCH_READS:
            return [nxt, bank | ((a + length + struct.unpack("b", operand)[0]) & 0xFFFF)]
        return [nxt]

    def _solve(self):
        live_in = {a: 0 for a in self.insts}        # least fixed point, grown from nothing
        preds = {a: [] for a in self.insts}
        for a, ss in self.succ.items():
            for s in ss:
                if s is not None and s in preds:
                    preds[s].append(a)
        live_out = {}
        work = list(self.insts)
        on = set(work)
        while work:
            a = work.pop()
            on.discard(a)
            out = 0
            for s in self.succ[a]:
                out |= ALL if s is None or s not in self.insts else live_in[s]
            reads, writes = self.eff[a]
            new_in = reads | (out & ~writes)
            live_out[a] = out
            if new_in != live_in[a]:
                live_in[a] = new_in
                for p in preds[a]:
                    if p not in on:
                        on.add(p)
                        work.append(p)
        for a in self.insts:
            if a not in live_out:
                out = 0
                for s in self.succ[a]:
                    out |= ALL if s is None or s not in self.insts else live_in[s]
                live_out[a] = out
        return live_out
