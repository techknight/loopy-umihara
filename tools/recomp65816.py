#!/usr/bin/env python3
"""Translate the traced 65816 code into C (docs/port-design.md).

Runs tools/dis65816.py's tracer with every tools/um_entries*.txt, splits the
instructions into blocks at every label and after every control transfer,
and emits C chunks: each chunk is one function with a label per block and a
switch that enters at any block. The output is generated from the user's
ROM and carries the DO-NOT-COMMIT stamp.

  recomp65816.py [ROM] --out-dir src/um_gen

Semantics are the processor's (src/snes/cpu.h has the helpers); nothing
game-specific is decided here. Widths come from the tracer: an instruction
reached with one M (or X) value uses it; one reached with both, or with an
unknown width (after PLP), tests the flag at run time.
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
CHUNK_INSTS = 1200
HOOKS = {0x0080ED: "um_hook_frame"}  # kernel NMI wait (docs/disasm.md "Kernel")

FLOW_END = {"RTS", "RTL", "RTI", "JMP", "JML", "BRA", "BRL", "STP", "BRK", "COP"}
BRANCH = {"BPL": "!cpu.n", "BMI": "cpu.n", "BVC": "!cpu.v", "BVS": "cpu.v",
          "BCC": "!cpu.c", "BCS": "cpu.c", "BNE": "!cpu.z", "BEQ": "cpu.z"}


class Widths(dict):
    def __init__(self, sink):
        super().__init__()
        self.sink = sink

    def __setitem__(self, k, v):
        self.sink[k].add((v[3], v[4]))
        super().__setitem__(k, v)


WIDTHS_FILE = os.path.join(HERE, "um_widths.txt")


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
    vals = {v for v in vals}
    return next(iter(vals)) if len(vals) == 1 and None not in vals else None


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

    # -- widths ---------------------------------------------------------
    def mx(self, a):
        off = self.insts[a][0]
        ws = self.widths.get(off, set())
        return one(m for m, x in ws), one(x for m, x in ws)

    # -- effective addresses ---------------------------------------------
    @staticmethod
    def ea(mode, o):
        b0 = f"0x{o[0]:02X}" if o else ""
        a16 = f"0x{(o[0] | (o[1] << 8)):04X}" if len(o) >= 2 else ""
        if mode == "dp":
            return f"(uint16_t)(cpu.d + {b0})", True
        if mode == "dpx":
            return f"(uint16_t)(cpu.d + {b0} + cpu.x)", True
        if mode == "dpy":
            return f"(uint16_t)(cpu.d + {b0} + cpu.y)", True
        if mode == "sr":
            return f"(uint16_t)(cpu.s + {b0})", True
        if mode == "idp":
            return f"(((uint32_t) cpu.db << 16) | um_rd16z((uint16_t)(cpu.d + {b0})))", False
        if mode == "idx":
            return f"(((uint32_t) cpu.db << 16) | um_rd16z((uint16_t)(cpu.d + {b0} + cpu.x)))", False
        if mode == "idy":
            return f"(((((uint32_t) cpu.db << 16) | um_rd16z((uint16_t)(cpu.d + {b0}))) + cpu.y) & 0xFFFFFF)", False
        if mode == "idl":
            return f"um_rd24z((uint16_t)(cpu.d + {b0}))", False
        if mode == "idly":
            return f"((um_rd24z((uint16_t)(cpu.d + {b0})) + cpu.y) & 0xFFFFFF)", False
        if mode == "isry":
            return f"(((((uint32_t) cpu.db << 16) | um_rd16z((uint16_t)(cpu.s + {b0}))) + cpu.y) & 0xFFFFFF)", False
        if mode == "abs":
            return f"(((uint32_t) cpu.db << 16) | {a16})", False
        if mode == "abx":
            return f"(((((uint32_t) cpu.db << 16) | {a16}) + cpu.x) & 0xFFFFFF)", False
        if mode == "aby":
            return f"(((((uint32_t) cpu.db << 16) | {a16}) + cpu.y) & 0xFFFFFF)", False
        if mode == "abl":
            return f"0x{(o[0] | (o[1] << 8) | (o[2] << 16)):06X}u", False
        if mode == "ablx":
            return f"((0x{(o[0] | (o[1] << 8) | (o[2] << 16)):06X}u + cpu.x) & 0xFFFFFF)", False
        raise ValueError(mode)

    # -- transfers ---------------------------------------------------------
    def jump(self, cur, target_norm, set_pb=None):
        """Code that continues at a static target."""
        pb = f"cpu.pb = 0x{set_pb:02X}; " if set_pb is not None else ""
        if (target_norm in self.leaders and self.chunk_of.get(target_norm) == self.chunk_of[cur]):
            return f"{pb}goto L_{target_norm:06X};"
        if set_pb is not None:
            return f"return 0x{(set_pb << 16) | (target_norm & 0xFFFF):06X}u;"
        return f"return ((uint32_t) cpu.pb << 16) | 0x{target_norm & 0xFFFF:04X}u;"

    # -- one instruction ----------------------------------------------------
    def inst(self, a):
        off, op, length = self.insts[a]
        mn, mode = D.OPS[op]
        o = self.rom[off + 1:off + length]
        pc16 = a & 0xFFFF
        m, x = self.mx(a)
        out = []

        def width_split(flag, fn):
            if flag is None:
                return [f"if (cpu.{'m' if flag_name[0]=='m' else 'xf'}) {{"] + fn(8) + ["} else {"] + fn(16) + ["}"]
            return fn(8 if flag else 16)

        def rd(w, ea, z):
            if w == 8:
                return f"um_rd8({ea})"
            return f"um_rd16z({ea})" if z else f"um_rd16({ea})"

        def wr(w, ea, z, v):
            if w == 8:
                return f"um_wr8({ea}, (uint8_t)({v}));"
            return f"um_wr16z({ea}, (uint16_t)({v}));" if z else f"um_wr16({ea}, (uint16_t)({v}));"

        def split(flagval, flagvar, fn):
            if flagval is None:
                return [f"if ({flagvar}) {{"] + fn(8) + ["} else {"] + fn(16) + ["}"]
            return fn(8 if flagval else 16)

        def imm_w():
            return 8 if length == 2 else 16

        def operand_value(w):
            """Lines computing `v` (the operand's value) for read ops."""
            if mode in ("immM", "immX"):
                val = o[0] if length == 2 else (o[0] | (o[1] << 8))
                return [f"v = 0x{val:X};"]
            ea, z = self.ea(mode, o)
            return [f"ea = {ea};", f"v = {rd(w, 'ea', z)};"]

        def immediate_or(flagval, flagvar, fn):
            if mode in ("immM", "immX"):
                return fn(imm_w())
            return split(flagval, flagvar, fn)

        A = ("cpu.m", m)
        X = ("cpu.xf", x)

        if mn in ("LDA", "ADC", "SBC", "AND", "ORA", "EOR", "CMP", "BIT"):
            def f(w):
                L = operand_value(w)
                mask = "0xFF" if w == 8 else "0xFFFF"
                if mn == "LDA":
                    L.append(f"cpu.a = (uint16_t)((cpu.a & ~{mask}) | v); um_nz{w}(v);")
                elif mn in ("ADC", "SBC"):
                    L.append(f"um_{mn.lower()}{w}((uint16_t) v);")
                elif mn in ("AND", "ORA", "EOR"):
                    opc = {"AND": "&", "ORA": "|", "EOR": "^"}[mn]
                    L.append(f"v = (cpu.a {opc} v) & {mask}; cpu.a = (uint16_t)((cpu.a & ~{mask}) | v); um_nz{w}(v);")
                elif mn == "CMP":
                    L.append(f"um_cmp{w}(cpu.a, v);")
                elif mn == "BIT":
                    if mode == "immM":
                        L.append(f"cpu.z = ((cpu.a & v) & {mask}) == 0;")
                    else:
                        top = 7 if w == 8 else 15
                        L.append(f"cpu.z = ((cpu.a & v) & {mask}) == 0; cpu.n = (v >> {top}) & 1; cpu.v = (v >> {top - 1}) & 1;")
                return L
            out += immediate_or(m, "cpu.m", f)
        elif mn in ("LDX", "LDY", "CPX", "CPY"):
            reg = "cpu.x" if mn[2] == "X" else "cpu.y"
            def f(w):
                L = operand_value(w)
                if mn.startswith("LD"):
                    L.append(f"{reg} = (uint16_t) v; um_nz{w}(v);")
                else:
                    L.append(f"um_cmp{w}({reg}, v);")
                return L
            out += immediate_or(x, "cpu.xf", f)
        elif mn in ("STA", "STZ", "STX", "STY"):
            src = {"STA": "cpu.a", "STZ": "0", "STX": "cpu.x", "STY": "cpu.y"}[mn]
            flag = (m, "cpu.m") if mn in ("STA", "STZ") else (x, "cpu.xf")
            ea, z = self.ea(mode, o)
            out.append(f"ea = {ea};")
            out += split(flag[0], flag[1], lambda w: [wr(w, "ea", z, src)])
        elif mn in ("INC", "DEC", "ASL", "LSR", "ROL", "ROR") and mode == "acc":
            out += split(m, "cpu.m", lambda w: [f"cpu.a = um_{mn.lower()}{w}_acc(cpu.a);"])
        elif mn in ("INC", "DEC", "ASL", "LSR", "ROL", "ROR", "TSB", "TRB"):
            ea, z = self.ea(mode, o)
            out.append(f"ea = {ea};")
            def f(w):
                r = rd(w, "ea", z)
                if mn in ("TSB", "TRB"):
                    return [f"v = {r};", f"v = um_{mn.lower()}{w}(v);", self.rmw_write(w, z)]
                return [f"v = {r};", f"v = um_{mn.lower()}{w}(v);", self.rmw_write(w, z)]
            out += split(m, "cpu.m", f)
        elif mn in ("INX", "INY", "DEX", "DEY"):
            reg = "cpu.x" if mn[2] == "X" else "cpu.y"
            d = "+ 1" if mn[0] == "I" else "- 1"
            out += split(x, "cpu.xf", lambda w: [
                f"{reg} = (uint16_t)(({reg} {d}) & {'0xFF' if w == 8 else '0xFFFF'}); um_nz{w}({reg});"])
        elif mn in ("TAX", "TAY"):
            reg = "cpu.x" if mn[2] == "X" else "cpu.y"
            out += split(x, "cpu.xf", lambda w: [
                f"{reg} = (uint16_t)(cpu.a & {'0xFF' if w == 8 else '0xFFFF'}); um_nz{w}({reg});"])
        elif mn in ("TXA", "TYA"):
            reg = "cpu.x" if mn[1] == "X" else "cpu.y"
            out += split(m, "cpu.m", lambda w: [
                f"cpu.a = (uint16_t)((cpu.a & 0xFF00) | ({reg} & 0xFF)); um_nz8(cpu.a);" if w == 8
                else f"cpu.a = {reg}; um_nz16(cpu.a);"])
        elif mn in ("TXY", "TYX"):
            d, s = ("cpu.y", "cpu.x") if mn == "TXY" else ("cpu.x", "cpu.y")
            out += split(x, "cpu.xf", lambda w: [f"{d} = {s}; um_nz{w}({d});"])
        elif mn == "TSX":
            out += split(x, "cpu.xf", lambda w: [
                f"cpu.x = (uint16_t)(cpu.s & {'0xFF' if w == 8 else '0xFFFF'}); um_nz{w}(cpu.x);"])
        elif mn == "TXS":
            out.append("cpu.s = cpu.x;")
        elif mn == "TCS":
            out.append("cpu.s = cpu.a;")
        elif mn == "TSC":
            out.append("cpu.a = cpu.s; um_nz16(cpu.a);")
        elif mn == "TCD":
            out.append("cpu.d = cpu.a; um_nz16(cpu.d);")
        elif mn == "TDC":
            out.append("cpu.a = cpu.d; um_nz16(cpu.a);")
        elif mn == "XBA":
            out.append("cpu.a = (uint16_t)((cpu.a >> 8) | (cpu.a << 8)); um_nz8(cpu.a);")
        elif mn in ("PHA", "PHX", "PHY"):
            reg = {"PHA": "cpu.a", "PHX": "cpu.x", "PHY": "cpu.y"}[mn]
            flag = (m, "cpu.m") if mn == "PHA" else (x, "cpu.xf")
            out += split(flag[0], flag[1], lambda w: [
                f"um_push8((uint8_t) {reg});" if w == 8 else f"um_push16({reg});"])
        elif mn in ("PLA", "PLX", "PLY"):
            reg = {"PLA": "cpu.a", "PLX": "cpu.x", "PLY": "cpu.y"}[mn]
            flag = (m, "cpu.m") if mn == "PLA" else (x, "cpu.xf")
            def f(w):
                if w == 8:
                    if mn == "PLA":
                        return ["v = um_pull8(); cpu.a = (uint16_t)((cpu.a & 0xFF00) | v); um_nz8(v);"]
                    return [f"{reg} = um_pull8(); um_nz8({reg});"]
                return [f"{reg} = um_pull16(); um_nz16({reg});"]
            out += split(flag[0], flag[1], f)
        elif mn == "PHP":
            out.append("um_push8(um_getp());")
        elif mn == "PLP":
            out.append("um_setp(um_pull8());")
        elif mn == "PHB":
            out.append("um_push8(cpu.db);")
        elif mn == "PLB":
            out.append("cpu.db = um_pull8(); um_nz8(cpu.db);")
        elif mn == "PHD":
            out.append("um_push16(cpu.d);")
        elif mn == "PLD":
            out.append("cpu.d = um_pull16(); um_nz16(cpu.d);")
        elif mn == "PHK":
            out.append("um_push8(cpu.pb);")
        elif mn == "PEA":
            out.append(f"um_push16(0x{(o[0] | (o[1] << 8)):04X});")
        elif mn == "PEI":
            out.append(f"um_push16(um_rd16z((uint16_t)(cpu.d + 0x{o[0]:02X})));")
        elif mn == "PER":
            rel = struct.unpack("<h", o)[0]
            out.append(f"um_push16(0x{(pc16 + length + rel) & 0xFFFF:04X});")
        elif mn == "REP":
            out.append(f"um_setp(um_getp() & (uint8_t) ~0x{o[0]:02X});")
        elif mn == "SEP":
            out.append(f"um_setp(um_getp() | 0x{o[0]:02X});")
        elif mn in ("CLC", "SEC", "CLI", "SEI", "CLD", "SED", "CLV"):
            var = {"C": "cpu.c", "I": "cpu.i", "D": "cpu.dflag", "V": "cpu.v"}[mn[2]]
            out.append(f"{var} = {1 if mn[0] == 'S' else 0};")
        elif mn == "XCE":
            out.append("um_xce();")
        elif mn in ("NOP", "WDM"):
            out.append(";")
        elif mn in ("MVN", "MVP"):
            out.append(f"um_{mn.lower()}(0x{o[0]:02X}, 0x{o[1]:02X});")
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
            out.append(f"um_push16(0x{(pc16 + 2) & 0xFFFF:04X});")
            out.append(self.jump(a, (a & 0xFF0000) | (o[0] | (o[1] << 8))))
        elif mn == "JSL":
            t = o[0] | (o[1] << 8) | (o[2] << 16)
            out.append(f"um_push8(cpu.pb); um_push16(0x{(pc16 + 3) & 0xFFFF:04X});")
            out.append(self.jump(a, t & 0x7FFFFF, set_pb=t >> 16))
        elif mn == "JMP" and mode == "ind":
            out.append(f"pc = ((uint32_t) cpu.pb << 16) | um_rd16z(0x{(o[0] | (o[1] << 8)):04X}); goto dispatch;")
        elif mn == "JMP" and mode == "iax":
            out.append(f"pc = ((uint32_t) cpu.pb << 16) | um_rd16(((uint32_t) cpu.pb << 16) | (uint16_t)(0x{(o[0] | (o[1] << 8)):04X} + cpu.x)); goto dispatch;")
        elif mn == "JSR" and mode == "iax":
            out.append(f"um_push16(0x{(pc16 + 2) & 0xFFFF:04X});")
            out.append(f"pc = ((uint32_t) cpu.pb << 16) | um_rd16(((uint32_t) cpu.pb << 16) | (uint16_t)(0x{(o[0] | (o[1] << 8)):04X} + cpu.x)); goto dispatch;")
        elif mn == "JML" and mode == "ial":
            out.append(f"pc = um_rd24z(0x{(o[0] | (o[1] << 8)):04X}); goto dispatch;")
        elif mn == "RTS":
            out.append("pc = ((uint32_t) cpu.pb << 16) | (uint16_t)(um_pull16() + 1); goto dispatch;")
        elif mn == "RTL":
            out.append("v = um_pull16(); cpu.pb = um_pull8(); pc = ((uint32_t) cpu.pb << 16) | (uint16_t)(v + 1); goto dispatch;")
        elif mn == "RTI":
            out.append("um_setp(um_pull8()); v = um_pull16(); cpu.pb = um_pull8(); pc = ((uint32_t) cpu.pb << 16) | v; goto dispatch;")
        elif mn in ("BRK", "COP", "STP", "WAI"):
            out.append(f"return 0x{a:06X}u | UM_EXIT_TRAP;")
        else:
            raise NotImplementedError(f"{a:06X} {mn} {mode}")
        return out

    @staticmethod
    def rmw_write(w, z):
        # Read-modify-write instructions store the high byte first.
        if w == 8:
            return "um_wr8(ea, (uint8_t) v);"
        if z:
            return "um_wr8((uint16_t)(ea + 1), (uint8_t)(v >> 8)); um_wr8(ea, (uint8_t) v);"
        return "um_wr8((ea + 1) & 0xFFFFFF, (uint8_t)(v >> 8)); um_wr8(ea, (uint8_t) v);"

    # -- chunks ------------------------------------------------------------
    def build(self, out_dir):
        addrs = sorted(self.insts)
        chunks = []
        cur = []
        for a in addrs:
            if cur and len(cur) >= CHUNK_INSTS and a in self.leaders:
                chunks.append(cur)
                cur = []
            if cur and a in self.leaders and (a >> 16) != (cur[-1] >> 16) and len(cur) > 0:
                chunks.append(cur)
                cur = []
            cur.append(a)
        if cur:
            chunks.append(cur)
        for i, ch in enumerate(chunks):
            for a in ch:
                self.chunk_of[a] = i
        # The first instruction of every chunk must be enterable.
        for ch in chunks:
            self.leaders.add(ch[0])

        os.makedirs(out_dir, exist_ok=True)
        table = []
        for i, ch in enumerate(chunks):
            lines = [f"// {STAMP}", '#include "snes/cpu.h"', '#include "snes/run.h"', "",
                     f"uint32_t um_chunk_{i:03d}(uint32_t pc)", "{",
                     "\tuint32_t ea; uint32_t v;", "\t(void) ea; (void) v;", "dispatch:",
                     "\tswitch (pc & 0x7FFFFF) {"]
            for a in ch:
                if a in self.leaders:
                    lines.append(f"\tcase 0x{a:06X}: goto L_{a:06X};")
            lines += ["\tdefault: return pc | UM_EXIT_MISS;", "\t}"]
            prev_flow_end = True
            for idx, a in enumerate(ch):
                off, op, length = self.insts[a]
                mn, mode = D.OPS[op]
                if a in self.leaders:
                    if not prev_flow_end:
                        pass  # falls through into the label
                    lines.append(f"L_{a:06X}:")
                    lines.append(f"\tif (--um_budget < 0) return ((uint32_t) cpu.pb << 16) | 0x{a & 0xFFFF:04X}u | UM_EXIT_BUDGET;")
                    if a in HOOKS:
                        lines.append(f"\t{{ int h = {HOOKS[a]}(0x{a & 0xFFFF:04X}); "
                                     f"if (h) {{ pc = um_hook_pc; if (h == 2) return pc; goto dispatch; }} }}")
                raw = self.rom[off:off + length].hex().upper()
                opd = D.Tracer.operand_text(self.tr, off)
                lines.append(f"\t// {a | 0x800000 if a < 0x400000 else a:06X} {raw:<8} {mn} {opd}")
                for l in self.inst(a):
                    lines.append("\t" + l)
                prev_flow_end = mn in FLOW_END
                # Falling off the end of a chunk (or into an instruction the
                # listing does not have) leaves through the dispatcher.
                nxt = (a & 0xFF0000) | ((a + length) & 0xFFFF)
                is_last = idx == len(ch) - 1 or ch[idx + 1] != nxt
                if not prev_flow_end and is_last:
                    lines.append(f"\treturn ((uint32_t) cpu.pb << 16) | 0x{nxt & 0xFFFF:04X}u;")
            lines.append("}")
            path = os.path.join(out_dir, f"recomp_{i:03d}.c")
            with open(path, "w", newline="\n") as f:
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
