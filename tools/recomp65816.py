#!/usr/bin/env python3
"""Translate the traced 65816 code into C (docs/port-design.md).

Runs tools/dis65816.py's tracer with every tools/um_entries*.txt (and the
run-time widths in tools/um_widths.txt), splits the instructions into
blocks at every label and after every control transfer, and emits C
chunks: each chunk is one function with a label per block and a switch
that enters at any block. The processor registers are local variables in
each chunk (src/snes/xlat.h), so the compiler keeps them in machine
registers and drops flag results nothing reads. The output is generated
from the user's ROM and carries the DO-NOT-COMMIT stamp.

  recomp65816.py [ROM] --out-dir src/um_gen

Semantics are the processor's (src/snes/xlat.h); nothing game-specific is
decided here. Widths come from the tracer: an instruction reached with one
M (or X) value uses it; one reached with both, or with an unknown width,
tests the flag at run time.
"""
import argparse
import glob
import os
import struct
import sys
from collections import defaultdict

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import dis65816 as D  # noqa: E402
import sfc  # noqa: E402

STAMP = "DO NOT" + " COMMIT: generated from the user's ROM by tools/recomp65816.py"
# Instructions per chunk function. The SH cross-compiler ran out of stack
# (internal compiler error) on 1200-instruction functions with the
# macro-expanded local-register code.
CHUNK_INSTS = 300
HOOKS = {0x0080ED: "um_hook_frame"}  # kernel NMI wait (docs/disasm.md "Kernel")
WIDTHS_FILE = os.path.join(HERE, "um_widths.txt")

FLOW_END = {"RTS", "RTL", "RTI", "JMP", "JML", "BRA", "BRL", "STP", "BRK", "COP", "WAI"}
BRANCH = {"BPL": "!N", "BMI": "N", "BVC": "!V", "BVS": "V",
          "BCC": "!C", "BCS": "C", "BNE": "!Z", "BEQ": "Z"}


class Widths(dict):
    def __init__(self, sink):
        super().__init__()
        self.sink = sink

    def __setitem__(self, k, v):
        self.sink[k].add((v[3], v[4]))
        super().__setitem__(k, v)


def trace(rom, entry_files):
    widths = defaultdict(set)
    known = D.load_widths(WIDTHS_FILE) if os.path.exists(WIDTHS_FILE) else {}
    tr = D.Tracer(rom, D.DATA_ANCHORS, known_mx=known)
    tr.insts = Widths(widths)
    reset = struct.unpack_from("<H", rom, 0x7FFC)[0]
    tr.add_entry(reset, m=1, x=1, e=1, kind="sub")
    for path in entry_files:
        for line in open(path):
            p = line.split("#", 1)[0].split()
            if len(p) != 2:
                continue
            if p[0] == "entry":
                a, m, x, e = D.parse_entry(p[1])
                tr.add_entry(a, m, x, e, kind="sub")
            elif p[0] == "table":
                a, n, width, m, x = D.parse_table(p[1])
                off = D.snes_to_file(a, len(rom))
                for i in range(n):
                    o = off + width * i
                    if width == 2:
                        t = (a & 0xFF0000) | struct.unpack_from("<H", rom, o)[0]
                    else:
                        t = rom[o] | (rom[o + 1] << 8) | (rom[o + 2] << 16)
                    tr.add_entry(t, m, x, 0, kind="sub")
    tr.run()
    return tr, widths


def one(vals):
    vals = set(vals)
    return next(iter(vals)) if len(vals) == 1 and None not in vals else None


def h2(v):
    return f"0x{v:02X}"


def h4(v):
    return f"0x{v:04X}"


class Emitter:
    def __init__(self, rom, tr, widths):
        self.rom = rom
        self.tr = tr
        self.widths = widths
        self.insts = {}  # normalised addr -> (off, op, length)
        for off, (addr24, op, length, m, x) in tr.insts.items():
            self.insts[addr24 & 0x7FFFFF] = (off, op, length)
        self.leaders = set()
        for a in tr.labels:
            if a in self.insts:
                self.leaders.add(a)
        for a, (off, op, length) in self.insts.items():
            mn, mode = D.OPS[op]
            if mn in FLOW_END or mn in BRANCH or mn in ("JSR", "JSL", "MVN", "MVP"):
                nxt = (a & 0xFF0000) | ((a + length) & 0xFFFF)
                if nxt in self.insts:
                    self.leaders.add(nxt)
        for h in HOOKS:
            if h in self.insts:
                self.leaders.add(h)
        # The frame hook's NMI returns to the BEQ after the CMP (run.c).
        if 0x0080F0 in self.insts:
            self.leaders.add(0x0080F0)
        self.chunk_of = {}

    def mx(self, a):
        off = self.insts[a][0]
        ws = self.widths.get(off, set())
        return one(m for m, x in ws), one(x for m, x in ws)

    @staticmethod
    def ea(mode, o):
        """(C expression, zero-bank) for a data address."""
        b0 = h2(o[0]) if o else ""
        a16 = h4(o[0] | (o[1] << 8)) if len(o) >= 2 else ""
        dbs = "((uint32_t) DB << 16)"
        if mode == "dp":
            return f"(uint16_t)(D + {b0})", True
        if mode == "dpx":
            return f"(uint16_t)(D + {b0} + X)", True
        if mode == "dpy":
            return f"(uint16_t)(D + {b0} + Y)", True
        if mode == "sr":
            return f"(uint16_t)(S + {b0})", True
        if mode == "idp":
            return f"({dbs} | um_rd16z((uint16_t)(D + {b0})))", False
        if mode == "idx":
            return f"({dbs} | um_rd16z((uint16_t)(D + {b0} + X)))", False
        if mode == "idy":
            return f"((({dbs} | um_rd16z((uint16_t)(D + {b0}))) + Y) & 0xFFFFFF)", False
        if mode == "idl":
            return f"um_rd24z((uint16_t)(D + {b0}))", False
        if mode == "idly":
            return f"((um_rd24z((uint16_t)(D + {b0})) + Y) & 0xFFFFFF)", False
        if mode == "isry":
            return f"((({dbs} | um_rd16z((uint16_t)(S + {b0}))) + Y) & 0xFFFFFF)", False
        if mode == "abs":
            return f"({dbs} | {a16})", False
        if mode == "abx":
            return f"((({dbs} | {a16}) + X) & 0xFFFFFF)", False
        if mode == "aby":
            return f"((({dbs} | {a16}) + Y) & 0xFFFFFF)", False
        if mode == "abl":
            return f"0x{(o[0] | (o[1] << 8) | (o[2] << 16)):06X}u", False
        if mode == "ablx":
            return f"((0x{(o[0] | (o[1] << 8) | (o[2] << 16)):06X}u + X) & 0xFFFFFF)", False
        raise ValueError(mode)

    # -- transfers ---------------------------------------------------------
    def jump(self, cur, target_norm, set_pb=None):
        pb = f"PB = {h2(set_pb)}; " if set_pb is not None else ""
        if target_norm in self.leaders and self.chunk_of.get(target_norm) == self.chunk_of[cur]:
            budget = ""
            if target_norm <= cur:
                ret = (f"0x{(set_pb << 16) | (target_norm & 0xFFFF):06X}u" if set_pb is not None
                       else f"(((uint32_t) PB << 16) | {h4(target_norm & 0xFFFF)})")
                budget = (f"if (--um_budget < 0) {{ {pb}XL_SAVE(); return {ret} | UM_EXIT_BUDGET; }} ")
            return f"{pb}{budget}goto L_{target_norm:06X};"
        if set_pb is not None:
            return f"PB = {h2(set_pb)}; XL_SAVE(); return 0x{(set_pb << 16) | (target_norm & 0xFFFF):06X}u;"
        return f"XL_SAVE(); return ((uint32_t) PB << 16) | {h4(target_norm & 0xFFFF)};"

    # -- one instruction ----------------------------------------------------
    def inst(self, a):
        # Dynamic transfers (RTS/RTL/RTI, indirect jumps) hand the new PC back
        # to the run loop instead of jumping back to this chunk's switch: that
        # back edge sent the SH cross-compiler into a crash (bisected to an
        # RTS in 80:8872's block; every chunk with such edges was affected).
        return [l.replace("goto dispatch;", "XL_SAVE(); return pc;") for l in self.inst_body(a)]

    def inst_body(self, a):
        off, op, length = self.insts[a]
        mn, mode = D.OPS[op]
        o = self.rom[off + 1:off + length]
        pc16 = a & 0xFFFF
        m, x = self.mx(a)
        out = []

        def rd(w, ea, z):
            if w == 8:
                return f"um_rd8({ea})"
            return f"um_rd16z({ea})" if z else f"um_rd16({ea})"

        def wr(w, ea, z, val):
            if w == 8:
                return f"um_wr8({ea}, (uint8_t)({val}));"
            return f"um_wr16z({ea}, (uint16_t)({val}));" if z else f"um_wr16({ea}, (uint16_t)({val}));"

        def rmw_write(w, z):
            if w == 8:
                return "um_wr8(ea, (uint8_t) v);"
            if z:
                return "um_wr8((uint16_t)(ea + 1), (uint8_t)(v >> 8)); um_wr8(ea, (uint8_t) v);"
            return "um_wr8((ea + 1) & 0xFFFFFF, (uint8_t)(v >> 8)); um_wr8(ea, (uint8_t) v);"

        def split(flagval, flagvar, fn):
            if flagval is None:
                return [f"if ({flagvar}) {{"] + fn(8) + ["} else {"] + fn(16) + ["}"]
            return fn(8 if flagval else 16)

        def operand_value(w):
            if mode in ("immM", "immX"):
                val = o[0] if length == 2 else (o[0] | (o[1] << 8))
                return [f"v = {h4(val)};"]
            ea, z = self.ea(mode, o)
            return [f"ea = {ea};", f"v = {rd(w, 'ea', z)};"]

        def immediate_or(flagval, flagvar, fn):
            if mode in ("immM", "immX"):
                return fn(8 if length == 2 else 16)
            return split(flagval, flagvar, fn)

        def mask(w):
            return "0xFF" if w == 8 else "0xFFFF"

        if mn in ("LDA", "ADC", "SBC", "AND", "ORA", "EOR", "CMP", "BIT"):
            def f(w):
                L = operand_value(w)
                if mn == "LDA":
                    L.append(f"A = (uint16_t)((A & ~{mask(w)}) | v); NZ{w}(v);")
                elif mn in ("ADC", "SBC"):
                    L.append(f"XL_{mn}{w}(v);")
                elif mn in ("AND", "ORA", "EOR"):
                    opc = {"AND": "&", "ORA": "|", "EOR": "^"}[mn]
                    L.append(f"v = (A {opc} v) & {mask(w)}; A = (uint16_t)((A & ~{mask(w)}) | v); NZ{w}(v);")
                elif mn == "CMP":
                    L.append(f"XL_CMP{w}(A, v);")
                elif mn == "BIT":
                    if mode == "immM":
                        L.append(f"Z = ((A & v) & {mask(w)}) == 0;")
                    else:
                        top = 7 if w == 8 else 15
                        L.append(f"Z = ((A & v) & {mask(w)}) == 0; N = (v >> {top}) & 1; V = (v >> {top - 1}) & 1;")
                return L
            out += immediate_or(m, "M", f)
        elif mn in ("LDX", "LDY", "CPX", "CPY"):
            reg = "X" if mn[2] == "X" else "Y"

            def f(w):
                L = operand_value(w)
                if mn.startswith("LD"):
                    L.append(f"{reg} = (uint16_t) v; NZ{w}(v);")
                else:
                    L.append(f"XL_CMP{w}({reg}, v);")
                return L
            out += immediate_or(x, "XF", f)
        elif mn in ("STA", "STZ", "STX", "STY"):
            src = {"STA": "A", "STZ": "0", "STX": "X", "STY": "Y"}[mn]
            flag = (m, "M") if mn in ("STA", "STZ") else (x, "XF")
            ea, z = self.ea(mode, o)
            out.append(f"ea = {ea};")
            out += split(flag[0], flag[1], lambda w: [wr(w, "ea", z, src)])
        elif mn in ("INC", "DEC", "ASL", "LSR", "ROL", "ROR") and mode == "acc":
            out += split(m, "M", lambda w: [
                f"v = A & {mask(w)}; XL_{mn}{w}(v); A = (uint16_t)((A & ~{mask(w)}) | v);"])
        elif mn in ("INC", "DEC", "ASL", "LSR", "ROL", "ROR", "TSB", "TRB"):
            ea, z = self.ea(mode, o)
            out.append(f"ea = {ea};")
            out += split(m, "M", lambda w: [f"v = {rd(w, 'ea', z)};", f"XL_{mn}{w}(v);", rmw_write(w, z)])
        elif mn in ("INX", "INY", "DEX", "DEY"):
            reg = "X" if mn[2] == "X" else "Y"
            d = "+ 1" if mn[0] == "I" else "- 1"
            out += split(x, "XF", lambda w: [f"{reg} = (uint16_t)(({reg} {d}) & {mask(w)}); NZ{w}({reg});"])
        elif mn in ("TAX", "TAY"):
            reg = "X" if mn[2] == "X" else "Y"
            out += split(x, "XF", lambda w: [f"{reg} = (uint16_t)(A & {mask(w)}); NZ{w}({reg});"])
        elif mn in ("TXA", "TYA"):
            reg = "X" if mn[1] == "X" else "Y"
            out += split(m, "M", lambda w: [
                f"A = (uint16_t)((A & 0xFF00) | ({reg} & 0xFF)); NZ8(A);" if w == 8
                else f"A = {reg}; NZ16(A);"])
        elif mn in ("TXY", "TYX"):
            d, s = ("Y", "X") if mn == "TXY" else ("X", "Y")
            out += split(x, "XF", lambda w: [f"{d} = {s}; NZ{w}({d});"])
        elif mn == "TSX":
            out += split(x, "XF", lambda w: [f"X = (uint16_t)(S & {mask(w)}); NZ{w}(X);"])
        elif mn == "TXS":
            out.append("S = X;")
        elif mn == "TCS":
            out.append("S = A;")
        elif mn == "TSC":
            out.append("A = S; NZ16(A);")
        elif mn == "TCD":
            out.append("D = A; NZ16(D);")
        elif mn == "TDC":
            out.append("A = D; NZ16(A);")
        elif mn == "XBA":
            out.append("A = (uint16_t)((A >> 8) | (A << 8)); NZ8(A);")
        elif mn in ("PHA", "PHX", "PHY"):
            reg = {"PHA": "A", "PHX": "X", "PHY": "Y"}[mn]
            flag = (m, "M") if mn == "PHA" else (x, "XF")
            out += split(flag[0], flag[1], lambda w: [f"PUSH8({reg});" if w == 8 else f"PUSH16({reg});"])
        elif mn in ("PLA", "PLX", "PLY"):
            reg = {"PLA": "A", "PLX": "X", "PLY": "Y"}[mn]
            flag = (m, "M") if mn == "PLA" else (x, "XF")

            def f(w):
                if w == 8:
                    if mn == "PLA":
                        return ["v = PULL8(); A = (uint16_t)((A & 0xFF00) | v); NZ8(v);"]
                    return [f"{reg} = PULL8(); NZ8({reg});"]
                return [f"{reg} = PULL16(); NZ16({reg});"]
            out += split(flag[0], flag[1], f)
        elif mn == "PHP":
            out.append("PUSH8(XL_GETP());")
        elif mn == "PLP":
            out.append("XL_SETP(PULL8());")
        elif mn == "PHB":
            out.append("PUSH8(DB);")
        elif mn == "PLB":
            out.append("DB = PULL8(); NZ8(DB);")
        elif mn == "PHD":
            out.append("PUSH16(D);")
        elif mn == "PLD":
            out.append("D = PULL16(); NZ16(D);")
        elif mn == "PHK":
            out.append("PUSH8(PB);")
        elif mn == "PEA":
            out.append(f"PUSH16({h4(o[0] | (o[1] << 8))});")
        elif mn == "PEI":
            out.append(f"PUSH16(um_rd16z((uint16_t)(D + {h2(o[0])})));")
        elif mn == "PER":
            rel = struct.unpack("<h", o)[0]
            out.append(f"PUSH16({h4((pc16 + length + rel) & 0xFFFF)});")
        elif mn in ("REP", "SEP"):
            # Only the named flags change. (Packing P with XL_GETP and
            # unpacking it with XL_SETP here sent the SH cross-compiler into
            # unbounded recursion.) SEP #$10 clears the index high bytes;
            # in emulation mode M and X stay set.
            val = 0 if mn == "REP" else 1
            names = [(0x80, "N"), (0x40, "V"), (0x20, "M"), (0x10, "XF"),
                     (0x08, "DF"), (0x04, "IF"), (0x02, "Z"), (0x01, "C")]
            parts = [f"{n} = {val};" for bit, n in names if o[0] & bit]
            if mn == "REP" and o[0] & 0x30:
                parts.append("if (cpu.e) { M = 1; XF = 1; }")
            if mn == "SEP" and o[0] & 0x10:
                parts.append("X &= 0xFF; Y &= 0xFF;")
            out.append(" ".join(parts) if parts else ";")
        elif mn in ("CLC", "SEC", "CLI", "SEI", "CLD", "SED", "CLV"):
            var = {"C": "C", "I": "IF", "D": "DF", "V": "V"}[mn[2]]
            out.append(f"{var} = {1 if mn[0] == 'S' else 0};")
        elif mn == "XCE":
            out.append("XL_XCE();")
        elif mn in ("NOP", "WDM"):
            out.append(";")
        elif mn in ("MVN", "MVP"):
            out.append(f"XL_{mn}({h2(o[0])}, {h2(o[1])});")
        elif mn in BRANCH:
            rel = struct.unpack("b", o)[0]
            t = (a & 0xFF0000) | ((pc16 + length + rel) & 0xFFFF)
            out.append(f"if ({BRANCH[mn]}) {{ {self.jump(a, t)} }}")
        elif mn == "BRA":
            rel = struct.unpack("b", o)[0]
            out.append(self.jump(a, (a & 0xFF0000) | ((pc16 + length + rel) & 0xFFFF)))
        elif mn == "BRL":
            rel = struct.unpack("<h", o)[0]
            out.append(self.jump(a, (a & 0xFF0000) | ((pc16 + length + rel) & 0xFFFF)))
        elif mn == "JMP" and mode == "abs":
            out.append(self.jump(a, (a & 0xFF0000) | (o[0] | (o[1] << 8))))
        elif mn == "JML" and mode == "abl":
            t = o[0] | (o[1] << 8) | (o[2] << 16)
            out.append(self.jump(a, t & 0x7FFFFF, set_pb=t >> 16))
        elif mn == "JSR" and mode == "abs":
            out.append(f"PUSH16({h4((pc16 + 2) & 0xFFFF)});")
            out.append(self.jump(a, (a & 0xFF0000) | (o[0] | (o[1] << 8))))
        elif mn == "JSL":
            t = o[0] | (o[1] << 8) | (o[2] << 16)
            out.append(f"PUSH8(PB); PUSH16({h4((pc16 + 3) & 0xFFFF)});")
            out.append(self.jump(a, t & 0x7FFFFF, set_pb=t >> 16))
        elif mn == "JMP" and mode == "ind":
            out.append(f"pc = ((uint32_t) PB << 16) | um_rd16z({h4(o[0] | (o[1] << 8))}); goto dispatch;")
        elif mn == "JMP" and mode == "iax":
            out.append(f"pc = ((uint32_t) PB << 16) | um_rd16(((uint32_t) PB << 16) | (uint16_t)({h4(o[0] | (o[1] << 8))} + X)); goto dispatch;")
        elif mn == "JSR" and mode == "iax":
            out.append(f"PUSH16({h4((pc16 + 2) & 0xFFFF)});")
            out.append(f"pc = ((uint32_t) PB << 16) | um_rd16(((uint32_t) PB << 16) | (uint16_t)({h4(o[0] | (o[1] << 8))} + X)); goto dispatch;")
        elif mn == "JML" and mode == "ial":
            out.append(f"pc = um_rd24z({h4(o[0] | (o[1] << 8))}); PB = (uint8_t)(pc >> 16); goto dispatch;")
        elif mn == "RTS":
            out.append("v = PULL16(); pc = ((uint32_t) PB << 16) | (uint16_t)(v + 1); goto dispatch;")
        elif mn == "RTL":
            out.append("v = PULL16(); PB = PULL8(); pc = ((uint32_t) PB << 16) | (uint16_t)(v + 1); goto dispatch;")
        elif mn == "RTI":
            out.append("XL_SETP(PULL8()); v = PULL16(); PB = PULL8(); pc = ((uint32_t) PB << 16) | v; goto dispatch;")
        elif mn in ("BRK", "COP", "STP", "WAI"):
            out.append(f"XL_SAVE(); return 0x{a:06X}u | UM_EXIT_TRAP;")
        else:
            raise NotImplementedError(f"{a:06X} {mn} {mode}")
        return out

    # -- chunks ------------------------------------------------------------
    def build(self, out_dir):
        addrs = sorted(self.insts)
        chunks = []
        cur = []
        for a in addrs:
            if cur and len(cur) >= CHUNK_INSTS and a in self.leaders:
                chunks.append(cur)
                cur = []
            if cur and a in self.leaders and (a >> 16) != (cur[-1] >> 16):
                chunks.append(cur)
                cur = []
            cur.append(a)
        if cur:
            chunks.append(cur)
        for i, ch in enumerate(chunks):
            for a in ch:
                self.chunk_of[a] = i
        for ch in chunks:
            self.leaders.add(ch[0])

        os.makedirs(out_dir, exist_ok=True)
        for old in glob.glob(os.path.join(out_dir, "recomp_*.c")):
            os.unlink(old)
        table = []
        for i, ch in enumerate(chunks):
            lines = [f"// {STAMP}", '#include "snes/xlat.h"', "",
                     f"uint32_t um_chunk_{i:03d}(uint32_t pc)", "{",
                     "\tXL_LOAD();", "\tuint32_t ea; uint32_t v; uint8_t xl_c; uint16_t xl_lo;",
                     "\t(void) ea; (void) v; (void) xl_c; (void) xl_lo;",
                     "dispatch:",
                     "\tif (--um_budget < 0) { XL_SAVE(); return pc | UM_EXIT_BUDGET; }",
                     "\tswitch (pc & 0x7FFFFF) {"]
            for a in ch:
                if a in self.leaders:
                    lines.append(f"\tcase 0x{a:06X}: goto L_{a:06X};")
            lines += ["\tdefault: XL_SAVE(); return pc | UM_EXIT_MISS;", "\t}"]
            for idx, a in enumerate(ch):
                off, op, length = self.insts[a]
                mn, mode = D.OPS[op]
                if a in self.leaders:
                    lines.append(f"L_{a:06X}:")
                    if a in HOOKS:
                        lines.append(f"\t{{ int h; XL_SAVE(); h = {HOOKS[a]}({h4(a & 0xFFFF)}); XL_RELOAD(); "
                                     f"if (h) return um_hook_pc; }}")
                raw = self.rom[off:off + length].hex().upper()
                opd = D.Tracer.operand_text(self.tr, off)
                lines.append(f"\t// {a | 0x800000 if a < 0x400000 else a:06X} {raw:<8} {mn} {opd}")
                for l in self.inst(a):
                    lines.append("\t" + l)
                nxt = (a & 0xFF0000) | ((a + length) & 0xFFFF)
                is_last = idx == len(ch) - 1 or ch[idx + 1] != nxt
                if mn not in FLOW_END and is_last:
                    lines.append(f"\tXL_SAVE(); return ((uint32_t) PB << 16) | {h4(nxt & 0xFFFF)};")
            lines.append("}")
            with open(os.path.join(out_dir, f"recomp_{i:03d}.c"), "w", newline="\n") as f:
                f.write("\n".join(lines) + "\n")
            table.append((ch[0], ch[-1], i))

        hdr = [f"// {STAMP}", "#ifndef UM_RECOMP_H", "#define UM_RECOMP_H", "#include <stdint.h>"]
        for _, _, i in table:
            hdr.append(f"uint32_t um_chunk_{i:03d}(uint32_t pc);")
        hdr += ["typedef struct { uint32_t first, last; uint32_t (*fn)(uint32_t); } um_chunk_t;",
                "static const um_chunk_t um_chunks[] = {"]
        for first, last, i in table:
            hdr.append(f"\t{{ 0x{first:06X}, 0x{last:06X}, um_chunk_{i:03d} }},")
        hdr += ["};", f"#define UM_NCHUNKS {len(table)}", "#endif"]
        with open(os.path.join(out_dir, "recomp.h"), "w", newline="\n") as f:
            f.write("\n".join(hdr) + "\n")
        return len(chunks), len(self.insts), len(self.leaders)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("rom", nargs="?")
    ap.add_argument("--out-dir", default=os.path.join(HERE, "..", "src", "um_gen"))
    args = ap.parse_args()
    rom = open(args.rom, "rb").read() if args.rom else sfc.require().data
    entry_files = sorted(glob.glob(os.path.join(HERE, "um_entries*.txt")))
    tr, widths = trace(rom, entry_files)
    em = Emitter(rom, tr, widths)
    nch, ninst, nlead = em.build(args.out_dir)
    mixed = sum(1 for ws in widths.values() if len({m for m, x in ws}) > 1 or len({x for m, x in ws}) > 1)
    print(f"recomp: {ninst} instructions, {nlead} blocks, {nch} chunks, "
          f"{mixed} instructions with run-time width tests, "
          f"{len(set(tr.warnings))} tracer warnings")


if __name__ == "__main__":
    main()
