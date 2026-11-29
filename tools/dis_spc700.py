#!/usr/bin/env python3
# Umihara Kawase for the Casio Loopy
# Copyright (C) 2026 Derek Quenneville
# SPDX-License-Identifier: GPL-2.0-or-later
"""Tracing SPC700 disassembler for the sound driver Puzzle Bobble uploads
(Phase 4 of the finishing plan; docs/audio.md). Modelled on
tools/dis65816.py: recursive descent from the entry points, the direct
page flag P tracked through SETP/CLRP, JMP [!abs+X] tables enumerated
while their pointers land in code, CALL/PCALL/TCALL followed, and the
data chunks of the image fenced off so a bad pointer cannot smear the
listing.

Usage:
  python tools/dis_spc700.py ROM [--alt] [--entry AAAA]... [--table AAAA:N]...
                                 [--out listing.txt] [--io-xref]

The image comes from tools/spc_image.py (the ROM's three upload blocks);
the default entry is where block C jumps ($1000). --io-xref appends every
access to the I/O page ($F0..$FF) and every DSP register write whose
register number is a literal (MOV $F2,#reg then MOV $F3,...).
"""
import argparse
import os
import sys
from collections import defaultdict

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import um_spc as spc_image  # noqa: E402  (Umihara Kawase's image)

# ----------------------------------------------------------------- opcodes
# Operand kinds: the byte count and how the bytes read.
#   ''      none            'dp' dp            'dpx' dp+X      'dpy' dp+Y
#   'abs'   !abs            'absx' !abs+X      'absy' !abs+Y   'iabsx' [!abs+X]
#   'idpx'  [dp+X]          'idpy' [dp]+Y      'imm' #imm      'rel' rel
#   'dpdp'  dp,dp (src,dst) 'dpimm' dp,#imm    'dprel' dp,rel  'mbit' mem.bit
#   'up'    PCALL up        'bitrel' dp.bit,rel (bit in the opcode)
OPS = {}


def _fill():
    branches = ["BPL", "BMI", "BVC", "BVS", "BCC", "BCS", "BNE", "BEQ"]
    x0 = ["NOP", "CLRP", "SETP", "CLRC", "SETC", "EI", "DI", "CLRV"]
    alu = ["OR", "AND", "EOR", "CMP", "ADC", "SBC"]
    for hi in range(16):
        base = hi << 4
        # x0
        if hi & 1:
            OPS[base] = (branches[hi >> 1], "rel")
        else:
            OPS[base] = (x0[hi >> 1], "")
        # x1: TCALL n
        OPS[base | 1] = (f"TCALL {hi}", "")
        # x2 / x3: SET1/CLR1 and BBS/BBC on bit hi>>1
        bit = hi >> 1
        if hi & 1:
            OPS[base | 2] = (f"CLR1 dp.{bit}", "dp")
            OPS[base | 3] = (f"BBC dp.{bit}", "dprel")
        else:
            OPS[base | 2] = (f"SET1 dp.{bit}", "dp")
            OPS[base | 3] = (f"BBS dp.{bit}", "dprel")
        # x4..x9 for the six ALU rows (hi 0..B), then MOV rows C..F
        if hi < 12:
            mn = alu[hi >> 1]
            if hi & 1:
                OPS[base | 4] = (f"{mn} A,", "dpx")
                OPS[base | 5] = (f"{mn} A,", "absx")
                OPS[base | 6] = (f"{mn} A,", "absy")
                OPS[base | 7] = (f"{mn} A,", "idpy")
                OPS[base | 8] = (f"{mn}", "dpimm")
                OPS[base | 9] = (f"{mn} (X),(Y)", "")
            else:
                OPS[base | 4] = (f"{mn} A,", "dp")
                OPS[base | 5] = (f"{mn} A,", "abs")
                OPS[base | 6] = (f"{mn} A,(X)", "")
                OPS[base | 7] = (f"{mn} A,", "idpx")
                OPS[base | 8] = (f"{mn} A,", "imm")
                OPS[base | 9] = (f"{mn}", "dpdp")
    # The MOV rows and the odd ones out, by hand.
    for code, mn, kind in [
        (0xC4, "MOV", "dp_A"), (0xD4, "MOV", "dpx_A"), (0xE4, "MOV A,", "dp"),
        (0xF4, "MOV A,", "dpx"),
        (0xC5, "MOV", "abs_A"), (0xD5, "MOV", "absx_A"), (0xE5, "MOV A,", "abs"),
        (0xF5, "MOV A,", "absx"),
        (0xC6, "MOV (X),A", ""), (0xD6, "MOV", "absy_A"),
        (0xE6, "MOV A,(X)", ""), (0xF6, "MOV A,", "absy"),
        (0xC7, "MOV", "idpx_A"), (0xD7, "MOV", "idpy_A"),
        (0xE7, "MOV A,", "idpx"), (0xF7, "MOV A,", "idpy"),
        (0xC8, "CMP X,", "imm"), (0xD8, "MOV", "dp_X"), (0xE8, "MOV A,", "imm"),
        (0xF8, "MOV X,", "dp"),
        (0xC9, "MOV", "abs_X"), (0xD9, "MOV", "dpy_X"), (0xE9, "MOV X,", "abs"),
        (0xF9, "MOV X,", "dpy"),
        (0x0A, "OR1 C,", "mbit"), (0x1A, "DECW", "dp"), (0x2A, "OR1 C,/", "mbit"),
        (0x3A, "INCW", "dp"), (0x4A, "AND1 C,", "mbit"), (0x5A, "CMPW YA,", "dp"),
        (0x6A, "AND1 C,/", "mbit"), (0x7A, "ADDW YA,", "dp"),
        (0x8A, "EOR1 C,", "mbit"), (0x9A, "SUBW YA,", "dp"),
        (0xAA, "MOV1 C,", "mbit"), (0xBA, "MOVW YA,", "dp"),
        (0xCA, "MOV1", "mbit_C"), (0xDA, "MOVW", "dp_YA"), (0xEA, "NOT1", "mbit"),
        (0xFA, "MOV", "dpdp"),
        (0x0B, "ASL", "dp"), (0x1B, "ASL", "dpx"), (0x2B, "ROL", "dp"),
        (0x3B, "ROL", "dpx"), (0x4B, "LSR", "dp"), (0x5B, "LSR", "dpx"),
        (0x6B, "ROR", "dp"), (0x7B, "ROR", "dpx"), (0x8B, "DEC", "dp"),
        (0x9B, "DEC", "dpx"), (0xAB, "INC", "dp"), (0xBB, "INC", "dpx"),
        (0xCB, "MOV", "dp_Y"), (0xDB, "MOV", "dpx_Y"), (0xEB, "MOV Y,", "dp"),
        (0xFB, "MOV Y,", "dpx"),
        (0x0C, "ASL", "abs"), (0x1C, "ASL A", ""), (0x2C, "ROL", "abs"),
        (0x3C, "ROL A", ""), (0x4C, "LSR", "abs"), (0x5C, "LSR A", ""),
        (0x6C, "ROR", "abs"), (0x7C, "ROR A", ""), (0x8C, "DEC", "abs"),
        (0x9C, "DEC A", ""), (0xAC, "INC", "abs"), (0xBC, "INC A", ""),
        (0xCC, "MOV", "abs_Y"), (0xDC, "DEC Y", ""), (0xEC, "MOV Y,", "abs"),
        (0xFC, "INC Y", ""),
        (0x0D, "PUSH PSW", ""), (0x1D, "DEC X", ""), (0x2D, "PUSH A", ""),
        (0x3D, "INC X", ""), (0x4D, "PUSH X", ""), (0x5D, "MOV X,A", ""),
        (0x6D, "PUSH Y", ""), (0x7D, "MOV A,X", ""), (0x8D, "MOV Y,", "imm"),
        (0x9D, "MOV X,SP", ""), (0xAD, "CMP Y,", "imm"), (0xBD, "MOV SP,X", ""),
        (0xCD, "MOV X,", "imm"), (0xDD, "MOV A,Y", ""), (0xED, "NOTC", ""),
        (0xFD, "MOV Y,A", ""),
        (0x0E, "TSET1", "abs"), (0x1E, "CMP X,", "abs"), (0x2E, "CBNE", "dprel"),
        (0x3E, "CMP X,", "dp"), (0x4E, "TCLR1", "abs"), (0x5E, "CMP Y,", "abs"),
        (0x6E, "DBNZ", "dprel"), (0x7E, "CMP Y,", "dp"), (0x8E, "POP PSW", ""),
        (0x9E, "DIV YA,X", ""), (0xAE, "POP A", ""), (0xBE, "DAS A", ""),
        (0xCE, "POP X", ""), (0xDE, "CBNE", "dpxrel"), (0xEE, "POP Y", ""),
        (0xFE, "DBNZ Y,", "rel"),
        (0x0F, "BRK", ""), (0x1F, "JMP", "iabsx"), (0x2F, "BRA", "rel"),
        (0x3F, "CALL", "abs"), (0x4F, "PCALL", "up"), (0x5F, "JMP", "abs"),
        (0x6F, "RET", ""), (0x7F, "RETI", ""), (0x8F, "MOV", "dpimm"),
        (0x9F, "XCN A", ""), (0xAF, "MOV (X)+,A", ""), (0xBF, "MOV A,(X)+", ""),
        (0xCF, "MUL YA", ""), (0xDF, "DAA A", ""), (0xEF, "SLEEP", ""),
        (0xFF, "STOP", ""),
    ]:
        OPS[code] = (mn, kind)
    assert len(OPS) == 256, len(OPS)


_fill()

SIZES = {
    "": 1, "dp": 2, "dpx": 2, "dpy": 2, "imm": 2, "rel": 2, "idpx": 2,
    "idpy": 2, "up": 2, "dp_A": 2, "dpx_A": 2, "idpx_A": 2, "idpy_A": 2,
    "dp_X": 2, "dpy_X": 2, "dp_Y": 2, "dpx_Y": 2, "dp_YA": 2,
    "abs": 3, "absx": 3, "absy": 3, "iabsx": 3, "abs_A": 3, "absx_A": 3,
    "absy_A": 3, "abs_X": 3, "abs_Y": 3, "dpdp": 3, "dpimm": 3, "dprel": 3,
    "dpxrel": 3, "mbit": 3, "mbit_C": 3,
}

IO_NAMES = {
    0xF0: "TEST", 0xF1: "CONTROL", 0xF2: "DSPADDR", 0xF3: "DSPDATA",
    0xF4: "CPUIO0", 0xF5: "CPUIO1", 0xF6: "CPUIO2", 0xF7: "CPUIO3",
    0xF8: "AUXIO4", 0xF9: "AUXIO5", 0xFA: "T0TARGET", 0xFB: "T1TARGET",
    0xFC: "T2TARGET", 0xFD: "T0OUT", 0xFE: "T1OUT", 0xFF: "T2OUT",
}


def dsp_name(reg):
    v = reg & 0x0F
    ch = reg >> 4
    voice = {0: "VOLL", 1: "VOLR", 2: "PITCHL", 3: "PITCHH", 4: "SRCN",
             5: "ADSR1", 6: "ADSR2", 7: "GAIN", 8: "ENVX", 9: "OUTX"}
    glob = {0x0C: "MVOLL", 0x1C: "MVOLR", 0x2C: "EVOLL", 0x3C: "EVOLR",
            0x4C: "KON", 0x5C: "KOFF", 0x6C: "FLG", 0x7C: "ENDX",
            0x0D: "EFB", 0x2D: "PMON", 0x3D: "NON", 0x4D: "EON", 0x5D: "DIR",
            0x6D: "ESA", 0x7D: "EDL"}
    if reg in glob:
        return glob[reg]
    if v in voice:
        return f"V{ch}{voice[v]}"
    if v == 0x0F:
        return f"FIR{ch}"
    return f"DSP{reg:02X}"


class Tracer:
    def __init__(self, image, data_ranges):
        self.mem = image
        self.data = data_ranges
        self.visited = {}        # addr -> (length, P)
        self.labels = {}         # addr -> 'sub'|'loc'|'tbl'
        self.callers = defaultdict(set)
        self.queue = []
        self.notes = defaultdict(list)   # addr -> annotations
        self.unresolved = []
        self.tables = {}         # addr -> count
        self.io = []             # (addr, text)

    def in_data(self, a):
        return any(s <= a < e for s, e in self.data)

    def add_entry(self, a, p=0, kind="sub", caller=None):
        if caller is not None:
            self.callers[a].add(caller)
        if a not in self.labels or (kind == "sub" and self.labels[a] != "sub"):
            self.labels[a] = kind
        self.queue.append((a, p))

    def run(self):
        while self.queue:
            a, p = self.queue.pop()
            self.trace(a, p)

    def decode(self, a):
        op = self.mem[a]
        mn, kind = OPS[op]
        n = SIZES[kind]
        b = self.mem[a:a + n]
        return op, mn, kind, n, b

    def operand(self, a, kind, b, p):
        dpb = 0x100 if p else 0
        if kind == "":
            return "", None
        if kind in ("dp", "dp_A", "dp_X", "dp_Y", "dp_YA"):
            reg = {"dp_A": "A", "dp_X": "X", "dp_Y": "Y", "dp_YA": "YA"}.get(kind)
            t = f"${b[1]:02X}"
            return (f"{t},{reg}" if reg else t), dpb + b[1]
        if kind in ("dpx", "dpx_A", "dpx_Y"):
            t = f"${b[1]:02X}+X"
            reg = {"dpx_A": "A", "dpx_Y": "Y"}.get(kind)
            return (f"{t},{reg}" if reg else t), dpb + b[1]
        if kind in ("dpy", "dpy_X"):
            t = f"${b[1]:02X}+Y"
            return (f"{t},X" if kind == "dpy_X" else t), dpb + b[1]
        if kind == "imm":
            return f"#${b[1]:02X}", None
        if kind == "rel":
            t = (a + 2 + (b[1] - 256 if b[1] > 127 else b[1])) & 0xFFFF
            return f"${t:04X}", t
        if kind in ("idpx", "idpx_A"):
            t = f"[${b[1]:02X}+X]"
            return (f"{t},A" if kind == "idpx_A" else t), dpb + b[1]
        if kind in ("idpy", "idpy_A"):
            t = f"[${b[1]:02X}]+Y"
            return (f"{t},A" if kind == "idpy_A" else t), dpb + b[1]
        if kind == "up":
            return f"${0xFF00 + b[1]:04X}", 0xFF00 + b[1]
        w = b[1] | (b[2] << 8) if len(b) == 3 else 0
        if kind in ("abs", "abs_A", "abs_X", "abs_Y"):
            reg = {"abs_A": "A", "abs_X": "X", "abs_Y": "Y"}.get(kind)
            t = f"${w:04X}"
            return (f"{t},{reg}" if reg else t), w
        if kind in ("absx", "absx_A"):
            t = f"${w:04X}+X"
            return (f"{t},A" if kind == "absx_A" else t), w
        if kind in ("absy", "absy_A"):
            t = f"${w:04X}+Y"
            return (f"{t},A" if kind == "absy_A" else t), w
        if kind == "iabsx":
            return f"[${w:04X}+X]", w
        if kind == "dpdp":
            return f"${b[2]:02X},${b[1]:02X}", dpb + b[2]
        if kind == "dpimm":
            return f"${b[2]:02X},#${b[1]:02X}", dpb + b[2]
        if kind in ("dprel", "dpxrel"):
            t = (a + 3 + (b[2] - 256 if b[2] > 127 else b[2])) & 0xFFFF
            x = "+X" if kind == "dpxrel" else ""
            return f"${b[1]:02X}{x},${t:04X}", t
        if kind in ("mbit", "mbit_C"):
            addr = w & 0x1FFF
            bit = w >> 13
            t = f"${addr:04X}.{bit}"
            return (f"{t},C" if kind == "mbit_C" else t), addr
        return "?", None

    def trace(self, a, p):
        while True:
            if a in self.visited or self.in_data(a) or a >= 0xFFC0:
                return
            op, mn, kind, n, b = self.decode(a)
            self.visited[a] = (n, p)
            text, target = self.operand(a, kind, b, p)
            # The I/O page, as this instruction addresses it.
            if target is not None and 0xF0 <= target <= 0xFF and kind not in (
                    "rel", "dprel", "dpxrel", "up", "iabsx"):
                self.io.append((a, target, mn + text))
                self.notes[a].append(IO_NAMES[target])
                if target == 0xF2 and kind == "dpimm":
                    self.notes[a].append(dsp_name(b[1]))
            if mn.startswith("SETP"):
                p = 1
            elif mn.startswith("CLRP"):
                p = 0
            # Flow.
            if kind in ("rel", "dprel", "dpxrel"):
                self.add_entry(target, p, "loc", caller=a)
                if mn == "BRA":
                    return
            elif mn == "JMP" and kind == "abs":
                self.add_entry(target, p, "loc", caller=a)
                return
            elif mn == "JMP" and kind == "iabsx":
                self.enum_table(a, target, p)
                return
            elif mn in ("CALL", "PCALL"):
                self.add_entry(target, p, "sub", caller=a)
            elif mn.startswith("TCALL"):
                nn = int(mn.split()[1])
                v = 0xFFDE - 2 * nn
                t = self.mem[v] | (self.mem[v + 1] << 8)
                self.notes[a].append(f"-> ${t:04X}")
                if 0x0200 <= t < 0xFFC0:
                    self.add_entry(t, p, "sub", caller=a)
            elif mn in ("RET", "RETI", "STOP", "SLEEP", "BRK"):
                return
            a += n

    def enum_table(self, at, tbl, p):
        """JMP [!abs+X]: X is a byte offset, so up to 128 word entries;
        take them while they look like code (not data, not I/O, not
        the IPL) and stop at the first that does not."""
        n = 0
        self.labels.setdefault(tbl, "tbl")
        while n < 128:
            e = tbl + 2 * n
            if self.in_data(e):
                break
            t = self.mem[e] | (self.mem[e + 1] << 8)
            if t < 0x0200 or t >= 0xFFC0 or self.in_data(t):
                break
            self.add_entry(t, p, "loc", caller=at)
            n += 1
        self.tables[tbl] = n
        self.notes[at].append(f"table ${tbl:04X} x{n}")
        if n == 0:
            self.unresolved.append(at)

    def listing(self):
        out = []
        names = {}
        for a, k in self.labels.items():
            names[a] = f"{k}_{a:04X}"
        for a in sorted(self.visited):
            n, p = self.visited[a]
            if a in names:
                out.append(f"{names[a]}:")
            op, mn, kind, n, b = self.decode(a)
            text, target = self.operand(a, kind, b, p)
            if target in names and kind in ("rel", "dprel", "dpxrel", "abs",
                                            "up") and mn in (
                    "BPL", "BMI", "BVC", "BVS", "BCC", "BCS", "BNE", "BEQ",
                    "BRA", "JMP", "CALL", "PCALL", "CBNE", "DBNZ") or (
                    target in names and kind.startswith("dp") and "rel" in kind):
                text = text.replace(f"${target:04X}", names[target])
            hexs = " ".join(f"{x:02X}" for x in b)
            ins = f"{mn}{text}" if mn.endswith(",") or mn.endswith("/") else (
                f"{mn} {text}" if text else mn)
            note = "; " + ", ".join(self.notes[a]) if self.notes.get(a) else ""
            out.append(f"  {a:04X}  {hexs:<9} {ins:<28}{note}" + (
                "  [P=1]" if p else ""))
        return "\n".join(out)

    def report(self):
        subs = sorted(a for a, k in self.labels.items() if k == "sub")
        out = [f"; {len(self.visited)} instructions, {len(subs)} subroutines, "
               f"{len(self.tables)} jump tables"]
        for a in subs:
            out.append(f"; sub_{a:04X}  callers {len(self.callers[a])}")
        for t, n in sorted(self.tables.items()):
            out.append(f"; table ${t:04X}: {n} entries")
        for a in self.unresolved:
            out.append(f"; UNRESOLVED jump table at ${a:04X}")
        return "\n".join(out)

    def io_xref(self):
        out = ["; I/O page accesses"]
        for a, t, text in sorted(self.io):
            out.append(f";   {a:04X}  {IO_NAMES[t]:<9} {text}")
        return "\n".join(out)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("rom")
    ap.add_argument("--alt", action="store_true")
    ap.add_argument("--entry", action="append", default=[])
    ap.add_argument("--table", action="append", default=[])
    ap.add_argument("--out")
    ap.add_argument("--io-xref", action="store_true")
    args = ap.parse_args()
    d = open(args.rom, "rb").read()
    if len(d) % 0x8000 == 0x200:
        d = d[0x200:]
    b = spc_image.blocks(d)
    image, cmap, entry = spc_image.build_for_dis(d, b, args.alt)
    # Every chunk that does not hold the entry is data to the tracer;
    # the driver's own chunk may hold tables too, which the trace simply
    # never enters.
    data = []
    code = None
    for name, c in cmap:
        if c.size and not (c.dest <= entry < c.dest + c.size):
            data.append((c.dest, c.dest + c.size))
        elif c.size:
            code = (c.dest, c.dest + c.size)
    # Everything outside the entry's chunk that nothing uploaded is not
    # code either (Umihara Kawase: the RAM below and above the driver).
    if code:
        data += [(0, code[0]), (code[1], 0xFFC0)]
    tr = Tracer(image, data)
    if args.entry:
        for e in args.entry:
            tr.add_entry(int(e, 16), 0, "sub")
    else:
        tr.add_entry(entry, 0, "sub")
    for t in args.table:
        addr, n = t.split(":")
        addr = int(addr, 16)
        for i in range(int(n)):
            e = addr + 2 * i
            tr.add_entry(image[e] | (image[e + 1] << 8), 0, "loc", caller=addr)
        tr.tables[addr] = int(n)
    tr.run()
    text = tr.report() + "\n" + tr.listing() + "\n"
    if args.io_xref:
        text += tr.io_xref() + "\n"
    if args.out:
        open(args.out, "w", newline="\n").write(text)
        print(tr.report())
    else:
        print(text)


if __name__ == "__main__":
    main()
