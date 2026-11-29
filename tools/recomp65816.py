#!/usr/bin/env python3
# Umihara Kawase for the Casio Loopy
# Copyright (C) 2026 Derek Quenneville
# SPDX-License-Identifier: GPL-2.0-or-later
"""Translate the traced 65816 code into C (docs/port-design.md).

Runs tools/dis65816.py's tracer with every tools/um_entries*.txt (and the
run-time widths in tools/um_widths.txt), splits the instructions into
blocks at every label and after every control transfer, and emits C
chunks: each chunk is one function with a label per block and a switch
that enters at any block. The processor registers are local variables in
each chunk (src/snes/xlat.h). Memory access is specialised by addressing
mode: work RAM and ROM are indexed directly where the address form allows
(checked against the data bank at run time where it depends on it), and
everything else goes through the bus (src/snes/bus.h). The output is
generated from the user's ROM and carries the DO-NOT-COMMIT stamp.

  recomp65816.py [ROM] --out-dir src/um_gen

Semantics are the processor's (src/snes/xlat.h); nothing game-specific is
decided here. Widths come from the tracer: an instruction reached with one
M (or X) value uses it; one reached with both, or with an unknown width,
tests the flag at run time.
"""
import argparse
import glob
import os
import re
import struct
import sys
from collections import defaultdict

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import dis65816 as D  # noqa: E402
import sfc  # noqa: E402
import um_patches  # noqa: E402

STAMP = "DO NOT" + " COMMIT: generated from the user's ROM by tools/recomp65816.py"
# Instructions per chunk function, about. Smaller functions keep most
# branches in the SH short-branch range; the SH cross-compiler also crashed
# on 1200-instruction functions. Emitter.cut_bank cuts a bank into chunks of
# CHUNK_MIN..CHUNK_MAX instructions (CHUNK_INSTS -24%/+24%) where the least
# control flow crosses: a loop's back edge weighs CUT_LOOP, a call
# CUT_CALL, anything else 1.
CHUNK_INSTS = 500
CHUNK_MIN = 380
CHUNK_MAX = 620
CUT_LOOP = 4.0
CUT_CALL = 0.25
# Hot blocks (tools/hot_blocks.py from a LoopyMSE CPU profile): the hottest
# whole blocks, up to HOT_INSTS 65816 instructions, go into chunks that run
# from RAM (UM_HOT, src/snes/xlat.h), where LoopyMSE charges one cycle per
# fetch instead of three for cartridge ROM. Off: placed by address, the hot
# blocks lost their gotos to the cold code around them and every one became
# a chunk transfer; demo play took 27.4 ms busy per game frame against 24.8
# without (docs/port-design.md). It is the splitting that costs, not the
# placement: a whole chunk keeps all its gotos, and RAM_CHUNK_ADDRS below runs
# two of them from RAM for 2.5%.
HOT_FILE = os.path.join(HERE, "um_hot_blocks.txt")
HOT_INSTS = 0
# Whole chunks to run from RAM, from a console-priced profile of the whole
# game (tools/ram_chunks.py: cycles a byte, against the RAM left). A whole
# chunk keeps its internal gotos, which is what placing hot blocks by
# address destroyed; the cost is RAM, and the chunk must fit what is left of
# the 504 KB. Each is named by a 65816 address it holds, not by its number:
# new entries (a wider execution census) or other cuts renumber the chunks.
# 81:E72A begins the sprite builder's chunk, 17.5% of all chunk cycles over
# TASVideos movie 2823M (2026-11-16; 80:DFFB and 81:8C1F, chosen from demo
# 0, before). 81:8B6C (the collision routines) and 80:8000 (the kernel)
# came in when the framebuffer left RAM, picked from a profile with no
# chunk in RAM (UM_RAM_CHUNKS=): play 1.860 -> 1.848 fields a game frame;
# 80:DE3C, next in that ranking but for the credits' 82:CD66, when the
# data bank proof shrank the code: 1.779 -> 1.773.
RAM_CHUNK_ADDRS = {0x81E72A, 0x808F34, 0x818B6C, 0x808000, 0x80DE3C}
# Chunk boundaries asked for (block addresses, banks $80+ as listed): a hot
# region cut out of a larger chunk so that it alone fits the RAM left.
# 80:8F34-9088 (the OAM buffer routines 80:8F34, 8F92, 9009, 9048) took
# 3.5% of all cycles over the movie in 16 KB of a 41 KB chunk.
CHUNK_CUTS = {0x808F34, 0x809089}
# Call inlining (Emitter.plan_inlines): callees of at most INLINE_REGION
# instructions are copied into the chunk of each call site whose block is
# among the INLINE_HOT_BLOCKS hottest in HOT_FILE, up to INLINE_CHUNK_INSTS
# copied instructions a chunk (the SH cross-compiler has crashed on very
# large functions).
INLINE_REGION = 220
INLINE_HOT_BLOCKS = 1200
INLINE_CHUNK_INSTS = 700
# JSR/JSL into another chunk, and JSR (a,x), as a C call through um_ncall
# (Emitter.call, src/snes/run.c, src/snes/xlat.h).
NESTED_CALLS = True
HOOKS ={0x0080ED: "um_hook_frame"}  # kernel NMI wait (docs/disasm.md "Kernel")
# Routines replaced by C (JSL targets that return with RTL): the sound
# CPU's upload and command interface (docs/audio-port.md, src/snes/apu.c).
REPLACED = {0x1D8000: "um_apu_reset", 0x1D8004: "um_apu_command"}
# Routines written by hand in C (src/snes/hand.c): entry -> (function, last
# instruction address). The function runs the whole routine on `cpu` and
# memory and returns the PC it leaves to, or 0 for the translated code to
# run it (a processor state the hand version does not take).
HAND = {0x01E811: ("um_hand_01E811", 0x01E9F6),
        # the credits' frame (src/snes/hand.c): its entry, and the two places
        # the translated code comes back in after the calls it stops at
        0x02D02B: ("um_hand_02D02B", 0x02D4A9),
        0x02D07E: ("um_hand_02D07E", 0x02D4A9),
        0x02D0BE: ("um_hand_02D0BE", 0x02D4A9),
        # the title's menu: a hook that always declines (src/snes/hand.c)
        0x00EF41: ("um_hand_00EF41", 0x00EF41),
        # the REPLAY menus' shell, its start and its teardown: hooks that
        # decline after noting a menu is up, for the pad (src/snes/hand.c)
        0x02AB2A: ("um_hand_02AB2A", 0x02AB2A),
        0x02AC85: ("um_hand_02AC85", 0x02AC85)}
WIDTHS_FILE = os.path.join(HERE, "um_widths.txt")
# Widths read from the code where the census has none (the file says why).
WIDTHS_STATIC = os.path.join(HERE, "um_widths_static.txt")
# The direct page register is 0 everywhere but here: reset leaves it 0, and
# every other TCD loads #$0000 (kernel 80:8182, NMI 80:81B4, 80:DDEE) or is
# undone by a PLD of the value pushed before it; the sound routines' PLDs
# (9D:8017-8127) are in REPLACED code. 80:BD27 PHD / BD28 TCD (A = $1000 +
# ($021E >> 10)) ... BD69 PLD clears an object record through D. Outside this
# range direct-page operands are translated as absolute bank-0 addresses;
# host builds check D after each TCD/PLD and at chunk entry (xlat.h UM_DZERO).
D_NONZERO = (0x00BD28, 0x00BD69)

FLOW_END = {"RTS", "RTL", "RTI", "JMP", "JML", "BRA", "BRL", "STP", "BRK", "COP", "WAI"}
BRANCH = {"BPL": "!XL_N()", "BMI": "XL_N()", "BVC": "!V", "BVS": "V",
          "BCC": "!C", "BCS": "C", "BNE": "!XL_Z()", "BEQ": "XL_Z()"}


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
    known.update(D.load_widths(WIDTHS_STATIC))
    tr = D.Tracer(rom, D.DATA_ANCHORS, known_mx=known)
    tr.insts = Widths(widths)
    reset = struct.unpack_from("<H", rom, 0x7FFC)[0]
    tr.add_entry(reset, m=1, x=1, e=1, kind="sub")
    # Where the run loop can enter other than along a static edge: the CPU
    # vectors and every entry-file entry and table target (indirect
    # transfers, pushed returns; Emitter.db_analysis).
    tr.file_entries = {struct.unpack_from("<H", rom, 0x7FE4 + 2 * i)[0] for i in range(14)}
    for path in entry_files:
        for line in open(path):
            p = line.split("#", 1)[0].split()
            if len(p) == 2 and p[0] == "bound":
                a, n = D.parse_bound(p[1])
                tr.table_bounds[a] = n
    for path in entry_files:
        for line in open(path):
            p = line.split("#", 1)[0].split()
            if len(p) != 2:
                continue
            if p[0] == "entry":
                a, m, x, e = D.parse_entry(p[1])
                tr.add_entry(a, m, x, e, kind="sub")
                tr.file_entries.add(a & 0x7FFFFF)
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
                    tr.file_entries.add(t & 0x7FFFFF)
    tr.run()
    return tr, widths


def one(vals):
    vals = set(vals)
    return next(iter(vals)) if len(vals) == 1 and None not in vals else None


def h2(v):
    return f"0x{v:02X}"


def h4(v):
    return f"0x{v:04X}"


def h6(v):
    return f"0x{v:06X}u"


class Access:
    """How to read and write the operand of one instruction.

    pre:   statements computing temporaries (ea)
    cond:  C condition under which the fast forms apply (None = always)
    rd8/rd16: fast read expressions; wr8(val)/wr16(val): fast write statements
    slow:  C expression for the full 24-bit address (bus path)
    zero:  bank-0 address with 16-bit wrap for the second byte
    """

    def __init__(self, pre=(), cond=None, rd8=None, rd16=None, wr8=None, wr16=None,
                 slow="ea", zero=False, io=False):
        self.pre = list(pre)
        self.cond = cond
        self.rd8 = rd8
        self.rd16 = rd16
        self.wr8 = wr8
        self.wr16 = wr16
        self.slow = slow
        self.zero = zero
        self.io = io


def io_wr(addr, val):
    """C statement writing val to I/O address addr, known when generated:
    PPU registers and DMA channel registers directly (src/snes/io.c IoWrite
    does the same), everything else through um_io_wr."""
    if addr == 0x2118 or addr == 0x2119:
        return f"um_vram_wr({val}, {addr - 0x2118});"
    if 0x2100 <= addr <= 0x213F:
        return f"um_ppu_wr(0x{addr - 0x2100:02X}, {val});"
    if 0x4300 <= addr < 0x4380:
        return f"um_io.dma[{(addr >> 4) & 7}][{addr & 0xF}] = {val};"
    return f"um_io_wr({h4(addr)}, {val});"


def access(mode, o, dzero=False, db=None, pc=0):
    """dzero: the direct page register is known to be 0 here (see D_NONZERO).
    db: the data bank's class where Emitter.db_analysis proves it (bank &
    $3F for a bank with bit 6 clear, or $7E/$7F), else None; pc is the
    instruction's address for the host check."""
    b0 = h2(o[0]) if o else ""
    a16 = (o[0] | (o[1] << 8)) if len(o) >= 2 else 0
    a24 = (o[0] | (o[1] << 8) | (o[2] << 16)) if len(o) >= 3 else 0
    dbs = "((uint32_t) DB << 16)"
    wram = lambda i: f"um_wram[{i}]"  # noqa: E731

    def ram_forms(idx, pre=(), cond=None, slow="ea", max16=True):
        return Access(pre=pre, cond=cond,
                      rd8=wram(idx),
                      rd16=f"(uint16_t)({wram(idx)} | ({wram(f'({idx}) + 1')} << 8))",
                      wr8=lambda val: f"{wram(idx)} = (uint8_t)({val});",
                      wr16=lambda val: f"{{ uint16_t xl_w = (uint16_t)({val}); {wram(idx)} = (uint8_t) xl_w; {wram(f'({idx}) + 1')} = (uint8_t)(xl_w >> 8); }}",
                      slow=slow)

    def rom_forms(bank_expr, off, pre=(), cond=None, slow="ea"):
        # Banks with bit 6 clear only, and a bank and its mirror $80 above
        # are the same LoROM bank: the table holds 64 (bus.h um_rombank).
        if isinstance(bank_expr, int):
            rb = f"um_rombank[0x{bank_expr & 0x3F:02X}]"
        else:
            rb = f"um_rombank[({bank_expr}) & 0x3Fu]"
        return Access(pre=pre, cond=cond,
                      rd8=f"{rb}[{off}]",
                      rd16=f"(uint16_t)({rb}[{off}] | ({rb}[({off}) + 1] << 8))",
                      wr8=None, wr16=None, slow=slow)

    if mode == "dp" and dzero:
        return ram_forms(f"0x{o[0]:02X}u")
    if dzero:
        b0 = f"0x{o[0]:02X}u"
    dreg = "0" if dzero else "D"
    if mode in ("dp", "dpx", "dpy", "sr"):
        base = {"dp": "D", "dpx": dreg, "dpy": dreg, "sr": "S"}[mode]
        extra = {"dp": "", "dpx": " + X", "dpy": " + Y", "sr": ""}[mode]
        return Access(pre=[f"ea = (uint16_t)({base} + {b0}{extra});"],
                      rd8="ZRD8(ea)", rd16="ZRD16(ea)",
                      wr8=lambda val: f"ZWR8(ea, {val});",
                      wr16=lambda val: f"ZWR16(ea, {val});",
                      slow="ea", zero=True)
    if mode == "idp":
        return Access(pre=[f"ea = {dbs} | um_rd16z((uint16_t)({dreg} + {b0}));"])
    if mode == "idx":
        return Access(pre=[f"ea = {dbs} | um_rd16z((uint16_t)({dreg} + {b0} + X));"])
    if mode == "idy":
        return Access(pre=[f"ea = (({dbs} | um_rd16z((uint16_t)({dreg} + {b0}))) + Y) & 0xFFFFFF;"])
    if mode == "idl":
        return Access(pre=[f"ea = um_rd24z((uint16_t)({dreg} + {b0}));"])
    if mode == "idly":
        return Access(pre=[f"ea = (um_rd24z((uint16_t)({dreg} + {b0})) + Y) & 0xFFFFFF;"])
    if mode == "isry":
        return Access(pre=[f"ea = (({dbs} | um_rd16z((uint16_t)(S + {b0}))) + Y) & 0xFFFFFF;"])

    # A proved bank: no run-time test (a LoROM class), or work RAM outright
    # ($7E/$7F); the host checks the proof at each such access.
    lorom = db is not None and db < 0x40
    chk = [f"UM_DBCHECK(0x{db:02X}u, {h6(pc)});"] if db is not None else []
    pre = chk if lorom else []
    bank = db if lorom else "DB"
    if mode == "abs":
        slow = f"({dbs} | {h4(a16)})"
        if db in (0x7E, 0x7F) and a16 < 0xFFFF:
            return ram_forms(f"0x{((db - 0x7E) << 16) | a16:05X}", pre=chk, slow=slow)
        test = None if lorom else "!(DB & 0x40)"
        if a16 < 0x1FFF:
            return ram_forms(h4(a16), pre=pre, cond=test, slow=slow)
        if 0x8000 <= a16 < 0xFFFF:
            return rom_forms(bank, h4(a16 - 0x8000), pre=pre, cond=test, slow=slow)
        if 0x2000 <= a16 < 0x7FFF:
            return Access(pre=pre, cond=test,
                          rd8=f"um_io_rd({h4(a16)})",
                          rd16=f"(xl_lo = um_io_rd({h4(a16)}), (uint16_t)(xl_lo | (um_io_rd({h4(a16 + 1)}) << 8)))",
                          wr8=lambda val: io_wr(a16, f"(uint8_t)({val})"),
                          wr16=lambda val: f"{{ uint16_t xl_w = (uint16_t)({val}); {io_wr(a16, '(uint8_t) xl_w')} {io_wr(a16 + 1, '(uint8_t)(xl_w >> 8)')} }}",
                          slow=slow, io=True)
        return Access(pre=[f"ea = {slow};"])
    if mode in ("abx", "aby"):
        reg = "X" if mode == "abx" else "Y"
        slow = f"((({dbs} | {h4(a16)}) + {reg}) & 0xFFFFFF)"
        if db in (0x7E, 0x7F):
            idx = "0x10000 + ea" if db == 0x7F else "ea"
            return ram_forms(idx, pre=chk + [f"ea = {h4(a16)} + {reg};"], cond="(ea < 0xFFFF)", slow=slow)
        dbt = "" if lorom else "!(DB & 0x40) && "
        if a16 < 0x2000:
            return ram_forms("ea", pre=pre + [f"ea = {h4(a16)} + {reg};"],
                             cond=f"({dbt}ea < 0x1FFF)", slow=slow)
        if a16 >= 0x8000:
            return rom_forms(bank, "ea - 0x8000", pre=pre + [f"ea = {h4(a16)} + {reg};"],
                             cond=f"({dbt}ea < 0xFFFF)", slow=slow)
        return Access(pre=[f"ea = {slow};"])
    if mode == "abl":
        bank, off = a24 >> 16, a24 & 0xFFFF
        if bank in (0x7E, 0x7F) and (bank, off) != (0x7F, 0xFFFF):
            return ram_forms(f"0x{((bank - 0x7E) << 16) | off:05X}", slow=h6(a24))
        if not bank & 0x40 and off < 0x1FFF:
            return ram_forms(h4(off), slow=h6(a24))
        if not bank & 0x40 and 0x8000 <= off < 0xFFFF:
            return rom_forms(bank, h4(off - 0x8000), slow=h6(a24))
        return Access(pre=[f"ea = {h6(a24)};"])
    if mode == "ablx":
        bank, off = a24 >> 16, a24 & 0xFFFF
        slow = f"(({h6(a24)} + X) & 0xFFFFFF)"
        if bank == 0x7E:
            return ram_forms("ea", pre=[f"ea = {h4(off)} + X;"], slow=slow)
        if bank == 0x7F:
            return ram_forms("ea", pre=[f"ea = 0x{0x10000 + off:05X} + X;"], cond="(ea < 0x1FFFF)", slow=slow)
        if not bank & 0x40 and off >= 0x8000:
            return rom_forms(bank, "ea - 0x8000", pre=[f"ea = {h4(off)} + X;"], cond="(ea < 0xFFFF)", slow=slow)
        return Access(pre=[f"ea = {slow};"])
    raise ValueError(mode)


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
        for h in list(HOOKS) + list(REPLACED):
            if h in self.insts:
                self.leaders.add(h)
        # The frame hook's NMI returns to the BEQ after the CMP (run.c).
        if 0x0080F0 in self.insts:
            self.leaders.add(0x0080F0)
        self.chunk_of = {}
        self.idioms = 0
        self.blocks = []  # block number -> address (UM_PROF_BLOCK, blocks.txt)
        # Flag groups still read after each instruction (tools/flow65816.py).
        import flow65816 as F
        hooks = set(HOOKS) | set(REPLACED)
        self.live = F.Liveness(rom, self.insts, extra_exits=hooks, read_all=hooks).live_out
        self.decimal = self.decimal_windows()
        self.binary_only = 0     # ADC/SBC translated without the decimal test
        self.dbk = self.db_analysis()
        self.flags_dropped = 0
        self.ctx = None          # inline copy being emitted (plan_inlines)
        self.site_copy = None    # label prefix of the copy the current JSR/JSL enters
        self.emit_chunk = None   # chunk being emitted
        self.inlined_sites = 0
        self.inlined_insts = 0
        self.return_cases = 0    # return_switch cases, all chunks
        self.nested_sites = 0    # calls made as C calls (call)

    def decimal_windows(self):
        """The instructions that may run in decimal mode: after each SED up to
        its CLD. Everywhere else the decimal flag is clear, and ADC/SBC are
        translated binary-only (xlat.h ..FB; host builds trap if it is set):
        - reset clears it (80:8005 CLD) and so does the port's NMI entry
          (run.c), taken only at the frame hook, outside every window;
        - the translated code sets it only by SED (four, all in bank $80;
          the SEP #$B9 decodes at 80:CCEB/CD55/CDDF/CE46 are overlapping
          decodes, never code), each window runs straight to its CLD with
          branches only inside it and no call, return or PHP in between;
        - so every PHP pushes it clear, and PLP and RTI pull what PHP or the
          NMI entry pushed: the 16 PLP/RTI sites pair with their routine's
          PHP, the task switch 80:8174 with 80:817A's, or the task stacks
          80:8093 builds with P = 0 (ref/tas/plp_sources.py lists them).
        Anything else here (a SEP that sets D, a window that leaves early)
        stops the generator."""
        win = set()
        for a, (off, op, length) in sorted(self.insts.items()):
            mn, mode = D.OPS[op]
            if mn == "SEP" and self.rom[off + 1] & 0x08:
                raise SystemExit(f"recomp: SEP #${self.rom[off + 1]:02X} at {a:06X} sets decimal mode")
            if mn != "SED":
                continue
            inside, targets, b = [], [], a
            while True:
                b = (b & 0xFF0000) | ((b + self.insts[b][2]) & 0xFFFF)
                if b not in self.insts:
                    raise SystemExit(f"recomp: decimal window from {a:06X} runs out of code at {b:06X}")
                boff, bop, blen = self.insts[b]
                bmn = D.OPS[bop][0]
                if bmn == "CLD":
                    break
                if bmn in FLOW_END or bmn in ("JSR", "JSL", "PHP", "PLP", "SED", "MVN", "MVP"):
                    raise SystemExit(f"recomp: {bmn} at {b:06X} inside the decimal window from {a:06X}")
                if bmn in BRANCH:
                    rel = struct.unpack("b", self.rom[boff + 1:boff + 2])[0]
                    targets.append((b, (b & 0xFF0000) | ((b + blen + rel) & 0xFFFF)))
                inside.append(b)
            for src, t in targets:
                if not a < t <= b:
                    raise SystemExit(f"recomp: branch at {src:06X} leaves the decimal window {a:06X}-{b:06X}")
            win.update(inside)
        return win

    def db_analysis(self):
        """The data bank DB before each instruction where it is provable, as
        a class: bank & $3F for a bank with bit 6 clear ($00-$3F and
        $80-$BF, a bank and its mirror $80 above map alike; um_rombank),
        $7E or $7F exactly, None where not known. Absolute accesses then
        skip the run-time bank test (access()); host builds check every one
        (xlat.h UM_DBCHECK, run.c um_db_trap).

        DB changes only at PLB, MVN and MVP, and the port takes no
        interrupt but the NMI at the frame hook. So:
        - it is unknown wherever the run loop can enter other than along a
          static edge: the CPU vectors, every entry-file entry and table
          target, the hooks, the replaced and hand-written routines; a
          routine's entry otherwise meets its direct callers' banks, and a
          target of a jump table the tracer read meets its dispatching
          JMP/JSR (abs,X) sites' banks;
        - PLB takes a byte pushed in the same block by PHK (the code's own
          bank), PHB, PEA or LDA #imm8 / PHA; MVN/MVP take the destination;
        - a call keeps it only into code that reaches no PLB/MVN/MVP, no
          indirect transfer, hook or code outside the translation before
          returning (a return continuation is entered only after the
          callee's return, from the nested call or the run loop alike);
        - joins meet, and anything not reached from a known state is
          unknown."""
        UNSEEN = "unseen"

        def canon(v):
            if v is None:
                return None
            if not v & 0x40:
                return v & 0x3F
            return v if v in (0x7E, 0x7F) else None

        def meet(x, y):
            if x == UNSEEN:
                return y
            if y == UNSEEN:
                return x
            return x if x == y else None

        def nxt(a):
            return (a & 0xFF0000) | ((a + self.insts[a][2]) & 0xFFFF)

        def target(a):
            off, op, length = self.insts[a]
            mn, mode = D.OPS[op]
            o = self.rom[off + 1:off + length]
            if mode == "rel8":
                return (a & 0xFF0000) | ((a + length + struct.unpack("b", o)[0]) & 0xFFFF)
            if mode == "rel16":
                return (a & 0xFF0000) | ((a + length + struct.unpack("<h", o)[0]) & 0xFFFF)
            if mode == "abs" and mn in ("JMP", "JSR"):
                return (a & 0xFF0000) | (o[0] | (o[1] << 8))
            if mode == "abl" and mn in ("JML", "JSL"):
                return (o[0] | (o[1] << 8) | (o[2] << 16)) & 0x7FFFFF
            return None

        special = set(HOOKS) | set(REPLACED) | set(HAND) | {0x0080F0}
        # Entered other than along a static edge: the vectors and the entry
        # files (every indirect transfer is resolved into those or into the
        # jump tables below, docs/port-design.md "full static coverage"),
        # and the hooks. A routine reached only by direct calls starts with
        # what its callers meet at; a target of a jump table the tracer read
        # (JMP/JSR (abs,X)) with what its dispatching sites meet at.
        unknown_at = {a & 0x7FFFFF for a in self.tr.file_entries} | special
        table_of = defaultdict(set)
        for t in self.tr.table_targets:
            for c in self.tr.callers.get(t, ()):
                c &= 0x7FFFFF
                if c in self.insts and D.OPS[self.insts[c][1]][1] == "iax":
                    table_of[c].add(t)

        # A callee keeps DB only if it provably returns to its caller with
        # DB untouched: along every path from its entry the pushes and pulls
        # (of known widths) balance exactly at each RTS/RTL, never pull below
        # the entry and agree at joins; no S-relative store, TCS or TXS
        # (which could rewrite or move the return address: 80:8A04
        # dispatches by pushing its target and returning); no PLB, MVN or
        # MVP; no indirect transfer, RTI, hook or code outside the
        # translation; and everything it calls is such a callee too. The
        # replaced sound routines (C, src/snes/apu.c) leave DB alone.
        push = {"PHB": 1, "PHK": 1, "PHP": 1, "PHD": 2, "PEA": 2, "PEI": 2, "PER": 2,
                "PLB": -1, "PLP": -1, "PLD": -2}
        clean_memo = {}

        def clean(t):
            if t in REPLACED:
                return True
            if t not in clean_memo:
                clean_memo[t] = False        # recursion: not clean
                clean_memo[t] = walk(t)
            return clean_memo[t]

        def walk(t):
            # State: stack depth since the entry, whether DB is the
            # caller's, and the depths whose byte is the caller's DB (pushed
            # by PHB while it was). A PLB of such a byte restores it, so
            # PHB; PHK; PLB ... PLB; RTL keeps the caller's bank.
            seen = {}
            work = [(t, (0, True, frozenset()))]
            while work:
                a, st = work.pop()
                if a in seen:
                    if seen[a] != st:
                        return False
                    continue
                seen[a] = st
                d, mine, slots = st
                if a not in self.insts or a in HOOKS or a == 0x0080F0:
                    return False
                off, op, length = self.insts[a]
                mn, mode = D.OPS[op]
                m, x = self.mx(a)
                if mn in ("MVN", "MVP", "RTI", "WAI", "STP", "BRK", "COP", "TCS", "TXS"):
                    return False
                if mode in ("sr", "isry") and mn == "STA":
                    return False
                n = 0
                if mn in ("PHA", "PLA"):
                    if m is None:
                        return False
                    n = (1 if m else 2) * (1 if mn == "PHA" else -1)
                elif mn in ("PHX", "PHY", "PLX", "PLY"):
                    if x is None:
                        return False
                    n = (1 if x else 2) * (1 if mn[1] == "H" else -1)
                elif mn in push:
                    n = push[mn]
                if mn == "PLB":
                    mine = d in slots
                elif mn == "PHB" and mine:
                    slots = slots | {d + 1}
                if n > 0:
                    slots = frozenset(s for s in slots if s <= d) | (slots & {d + 1} if mn == "PHB" else set())
                d += n
                if n < 0:
                    slots = frozenset(s for s in slots if s <= d)
                if d < 0:
                    return False
                st = (d, mine, frozenset(slots))
                if mn in ("RTS", "RTL"):
                    if d != 0 or not mine:
                        return False
                    continue
                if mode == "iax" and table_of.get(a):
                    # Through a jump table the tracer read: every target.
                    if mn == "JSR":
                        if not all(clean(c) for c in table_of[a]):
                            return False
                        work.append((nxt(a), st))
                    else:
                        work += [(c, st) for c in table_of[a]]
                    continue
                if mode in ("ind", "iax", "ial"):
                    return False
                if mn in ("JSR", "JSL"):
                    c = target(a)
                    if c is None or not clean(c):
                        return False
                    work.append((nxt(a), st))
                    continue
                if mn in ("JMP", "JML", "BRA", "BRL") or mn in BRANCH:
                    c = target(a)
                    if c is None:
                        return False
                    work.append((c, st))
                    if mn not in BRANCH:
                        continue
                work.append((nxt(a), st))
            return True

        tainted = set()   # filled lazily through clean()

        # Blocks: a leader and the instructions falling through after it.
        state = {}
        blocks = {}
        for a in self.leaders:
            if a not in self.insts:
                continue
            run, b = [a], a
            while True:
                mn = D.OPS[self.insts[b][1]][0]
                if mn in FLOW_END or mn in BRANCH or mn in ("JSR", "JSL", "MVN", "MVP"):
                    break
                c = nxt(b)
                if c not in self.insts or c in self.leaders:
                    break
                run.append(c)
                b = c
            blocks[a] = run
        inb = {a: (None if a in unknown_at else UNSEEN) for a in blocks}
        work = [a for a in blocks]
        while work:
            lead = work.pop()
            db = inb[lead]
            stack = []
            a8 = None          # A's low byte after LDA #imm8 just before
            outs = []
            for a in blocks[lead]:
                state[a] = db
                off, op, length = self.insts[a]
                mn, mode = D.OPS[op]
                m, x = self.mx(a)
                o = self.rom[off + 1:off + length]
                la8, a8 = a8, None
                if mn == "PHK":
                    stack.append(canon((a >> 16) | 0x80))
                elif mn == "PHB":
                    stack.append(db if db != UNSEEN else None)
                elif mn == "PEA":
                    stack += [o[1], o[0]]
                elif mn == "PHA" and m == 1:
                    stack.append(la8)
                elif mn == "LDA" and mode == "immM" and m == 1:
                    a8 = o[0]
                elif mn == "PLB":
                    v = stack.pop() if stack else None
                    db = canon(v) if v is not None else None
                elif mn in ("MVN", "MVP"):
                    db = canon(o[0])
                    stack = []
                elif (mn in ("PHA", "PHX", "PHY", "PHD", "PHP", "PEI", "PER", "PLA", "PLX", "PLY",
                             "PLD", "PLP", "TCS", "TXS")
                      or mode in ("sr", "isry")
                      or (mn in ("STA", "STX", "STY", "STZ", "INC", "DEC", "ASL", "LSR", "ROL", "ROR",
                                 "TSB", "TRB") and mode != "acc")):
                    # Any other change to the stack or to memory (which may
                    # be the stack page): the pushed bytes are no longer
                    # followed, and a PLB after it gives an unknown bank.
                    stack = []
                last = a
            off, op, length = self.insts[last]
            mn, mode = D.OPS[op]
            if mode == "iax" and table_of.get(last):
                # JMP/JSR (abs,X) through a table the tracer read: each
                # target gets the bank here; after a JSR it holds if every
                # target keeps it.
                outs += [(t, db) for t in table_of[last] if t in blocks]
                c = nxt(last)
                if mn == "JSR" and c in blocks:
                    outs.append((c, db if all(clean(t) for t in table_of[last]) else None))
            elif mn in ("JSR", "JSL"):
                t = target(last)
                c = nxt(last)
                if t in blocks:
                    outs.append((t, state[last]))
                if c in blocks:
                    outs.append((c, state[last] if (t is not None and clean(t)) else None))
            elif mn not in ("RTS", "RTL", "RTI", "WAI", "STP", "BRK", "COP") and not (
                    mode in ("ind", "iax", "ial")):
                if mn in ("JMP", "JML", "BRA", "BRL") or mn in BRANCH:
                    t = target(last)
                    if t in blocks:
                        outs.append((t, db))
                if mn not in ("JMP", "JML", "BRA", "BRL"):
                    c = nxt(last)
                    if c in blocks:
                        outs.append((c, db))
            for t, v in outs:
                if t in unknown_at:
                    continue
                nv = meet(inb[t], v)
                if nv != inb[t]:
                    inb[t] = nv
                    work.append(t)
        self.db_clean_callees = sum(1 for v in clean_memo.values() if v)
        return {a: (v if v != UNSEEN else None) for a, v in state.items()}

    def mx(self, a):
        off = self.insts[a][0]
        ws = self.widths.get(off, set())
        return one(m for m, x in ws), one(x for m, x in ws)

    # -- transfers ---------------------------------------------------------
    def jump(self, cur, target_norm, set_pb=None):
        pb = f"PB = {h2(set_pb)}; " if set_pb is not None else ""
        ctx = self.ctx
        if ctx is not None and set_pb is None and target_norm in ctx["region"]:
            budget = ""
            if target_norm <= cur:
                budget = f"UM_BUDGET((((uint32_t) PB << 16) | {h4(target_norm & 0xFFFF)})); "
            return f"{budget}goto {ctx['prefix']}L_{target_norm:06X};"
        if target_norm in self.leaders and self.chunk_of.get(target_norm) == self.emit_chunk:
            budget = ""
            if target_norm <= cur:
                ret = (f"0x{(set_pb << 16) | (target_norm & 0xFFFF):06X}u" if set_pb is not None
                       else f"(((uint32_t) PB << 16) | {h4(target_norm & 0xFFFF)})")
                budget = f"UM_BUDGET({ret}); "
            return f"{pb}{budget}goto L_{target_norm:06X};"
        pb = f"PB = {h2(set_pb)}; " if set_pb is not None else ""
        if target_norm in self.block_idx:
            c, k = self.block_idx[target_norm]
            return f"{pb}XL_SAVE(); return UM_DIRECT({c}, {k});"
        if set_pb is not None:
            return f"PB = {h2(set_pb)}; XL_SAVE(); return 0x{(set_pb << 16) | (target_norm & 0xFFFF):06X}u;"
        return f"XL_SAVE(); return ((uint32_t) PB << 16) | {h4(target_norm & 0xFFFF)};"

    def call(self, cur, target, ret, set_pb=None):
        """A JSR/JSL's transfer to its callee, after the push; ret is the
        return address (normalised).

        A callee in another chunk is called through um_ncall (src/snes/
        run.c; NESTED_CALLS), which calls its chunk's function. If that
        returns the PC of ret, as a return to ret does when the callee's
        chunk does not hold ret, um_ncall returns 0 and the code goes on at
        ret's label by goto. Anything else (another PC or a direct block: a
        transfer the callee could not make itself) goes to um_nest, which
        dispatches as the run loop does until a chunk returns ret; a stop
        (exit bits, among them the frame hook's last-frame PC) or the call's
        frame gone goes up instead, in the end to the run loop. The order of
        65816 instructions is the run loop's, only made without leaving the
        caller. The run loop takes a PC's block by its address with bank
        $80-$FF folded; um_ncall's test masks bit 23 and keeps the exit bits.
        Over TASVideos movie 2823M, 53 returns a game frame went to another
        chunk than the one returning, each after a call into it (src/snes/
        run.c UM_STAT_*): two run-loop trips and a chunk entry a call."""
        j = self.jump(cur, target, set_pb)
        if not NESTED_CALLS or "UM_DIRECT(" not in j:
            return j
        cont = self.call_cont(ret)
        if cont is None:
            return j
        c, k = self.block_idx[target]
        self.nested_sites += 1
        pb = f"PB = {h2(set_pb)}; " if set_pb is not None else ""
        return (f"{pb}XL_SAVE(); {{ uint32_t xl_r = um_ncall(UM_DIRECT({c}, {k}), 0x{ret:06X}u); "
                f"if (!xl_r) {{ XL_RELOAD(); goto {cont}; }} return xl_r; }}")

    def call_cont(self, ret):
        """The label a nested call goes on at: ret's, here or in the inline
        copy being emitted, or None when this function has none."""
        ctx = self.ctx
        if ctx is not None and ret in ctx["region"]:
            return f"{ctx['prefix']}L_{ret:06X}"
        if ctx is None and ret in self.leaders and self.chunk_of.get(ret) == self.emit_chunk:
            return f"L_{ret:06X}"
        return None

    # -- memory statements ----------------------------------------------------
    @staticmethod
    def read(acc, w):
        """Statements that set v to the operand (width w)."""
        L = list(acc.pre)
        fast = acc.rd8 if w == 8 else acc.rd16
        if acc.zero or acc.cond is None and fast is not None:
            L.append(f"v = {fast};")
            return L
        if w == 8:
            slow = f"um_rd8({acc.slow})"
        else:
            slow = f"um_rd16({acc.slow})"
        if fast is None:
            L.append(f"v = {slow};")
        else:
            L.append(f"v = {acc.cond} ? {fast} : {slow};")
        return L

    @staticmethod
    def write(acc, w, val, rmw=False):
        """Statements that store val (width w); rmw = high byte first on the bus."""
        L = list(acc.pre)
        fast = acc.wr8 if w == 8 else acc.wr16
        if acc.zero:
            if w == 8:
                L.append(f"ZWR8(ea, {val});")
            elif rmw:
                L.append(f"{{ uint16_t xl_w = (uint16_t)({val}); ea2 = (uint16_t)(ea + 1); ZWR8(ea2, xl_w >> 8); ZWR8(ea, xl_w); }}")
            else:
                L.append(f"ZWR16(ea, {val});")
            return L
        if w == 8:
            slow = f"um_wr8({acc.slow}, (uint8_t)({val}));"
        elif rmw:
            slow = (f"{{ uint16_t xl_w = (uint16_t)({val}); ea2 = {acc.slow}; "
                    f"um_wr8((ea2 + 1) & 0xFFFFFF, (uint8_t)(xl_w >> 8)); um_wr8(ea2, (uint8_t) xl_w); }}")
        else:
            slow = f"um_wr16({acc.slow}, (uint16_t)({val}));"
        if fast is not None and acc.io and rmw and w == 16:
            fast = None   # keep the bus order for I/O read-modify-write
        if fast is None:
            L.append(slow)
        elif acc.cond is None:
            L.append(fast(val))
        else:
            L.append(f"if ({acc.cond}) {{ {fast(val)} }} else {{ {slow} }}")
        return L

    # -- one instruction ----------------------------------------------------
    def inst(self, a):
        # Dynamic transfers (RTS/RTL/RTI, indirect jumps) hand the new PC back
        # to the run loop instead of jumping back to this chunk's switch: that
        # back edge sent the SH cross-compiler into a crash.
        lines = [l.replace("goto dispatch;", "XL_SAVE(); return pc;") for l in self.inst_body(a)]
        if not self.live.get(a, 7) & 1:
            # N/Z of this result is overwritten before any read.
            new = [re.sub(r" ?NZ(?:8|16)\([A-Za-z_][A-Za-z_0-9]*\);", "", l) for l in lines]
            if new != lines:
                self.flags_dropped += 1
            lines = new
        return lines

    def inst_body(self, a):
        off, op, length = self.insts[a]
        mn, mode = D.OPS[op]
        o = self.rom[off + 1:off + length]
        pc16 = a & 0xFFFF
        m, x = self.mx(a)
        dz = not D_NONZERO[0] <= a <= D_NONZERO[1]
        fl = self.live.get(a, 7)   # flag groups still read afterwards (XLF_*)
        out = []

        def split(flagval, flagvar, fn):
            if flagval is None:
                return [f"if ({flagvar}) {{"] + fn(8) + ["} else {"] + fn(16) + ["}"]
            return fn(8 if flagval else 16)

        def operand_value(w):
            if mode in ("immM", "immX"):
                val = o[0] if length == 2 else (o[0] | (o[1] << 8))
                return [f"v = {h4(val)};"]
            return self.read(access(mode, o, dz, self.dbk.get(a), a), w)

        def immediate_or(flagval, flagvar, fn):
            if mode in ("immM", "immX"):
                return fn(8 if length == 2 else 16)
            return split(flagval, flagvar, fn)

        def mask(w):
            return "0xFF" if w == 8 else "0xFFFF"

        def set_a(w, val):
            if w == 16:
                return f"A = (uint16_t)({val});"
            return f"A = (uint16_t)((A & 0xFF00) | (({val}) & 0xFF));"

        if mn in ("LDA", "ADC", "SBC", "AND", "ORA", "EOR", "CMP", "BIT"):
            def f(w):
                L = operand_value(w)
                if mn == "LDA":
                    L.append(f"{set_a(w, 'v')} NZ{w}(v);")
                elif mn in ("ADC", "SBC"):
                    if a in self.decimal:
                        L.append(f"XL_{mn}{w}F(v, {fl});")
                    else:
                        L.append(f"XL_{mn}{w}FB(v, {fl}, {h6(a)});")
                        self.binary_only += 1
                elif mn in ("AND", "ORA", "EOR"):
                    opc = {"AND": "&", "ORA": "|", "EOR": "^"}[mn]
                    L.append(f"v = (A {opc} v) & {mask(w)}; {set_a(w, 'v')} NZ{w}(v);")
                elif mn == "CMP":
                    L.append(f"XL_CMP{w}F(A, v, {fl});")
                elif mn == "BIT":
                    if mode == "immM":
                        if fl & 1:
                            L.append(f"XL_SETZ(((A & v) & {mask(w)}) == 0);")
                    else:
                        L.append(f"XL_BIT{w}F(v, {fl});")
                return L
            out += immediate_or(m, "M", f)
        elif mn in ("LDX", "LDY", "CPX", "CPY"):
            reg = "X" if mn[2] == "X" else "Y"

            def f(w):
                L = operand_value(w)
                if mn.startswith("LD"):
                    L.append(f"{reg} = (uint16_t) v; NZ{w}(v);")
                else:
                    L.append(f"XL_CMP{w}F({reg}, v, {fl});")
                return L
            out += immediate_or(x, "XF", f)
        elif mn in ("STA", "STZ", "STX", "STY"):
            src = {"STA": "A", "STZ": "0", "STX": "X", "STY": "Y"}[mn]
            flag = (m, "M") if mn in ("STA", "STZ") else (x, "XF")
            acc = access(mode, o, dz, self.dbk.get(a), a)
            out += split(flag[0], flag[1], lambda w: self.write(acc, w, src))
        elif mn in ("INC", "DEC", "ASL", "LSR", "ROL", "ROR") and mode == "acc":
            out += split(m, "M", lambda w: [
                f"v = A & {mask(w)}; (void) XL_{mn}{w}F(v, {fl}); {set_a(w, 'v')}"])
        elif mn in ("INC", "DEC", "ASL", "LSR", "ROL", "ROR", "TSB", "TRB"):
            acc = access(mode, o, dz, self.dbk.get(a), a)

            def f(w):
                L = self.read(acc, w)
                L.append(f"(void) XL_{mn}{w}F(v, {fl});")
                wacc = Access(pre=[], cond=acc.cond, rd8=acc.rd8, rd16=acc.rd16, wr8=acc.wr8,
                              wr16=acc.wr16, slow=acc.slow, zero=acc.zero, io=acc.io)
                L += self.write(wacc, w, "v", rmw=True)
                return L
            out += split(m, "M", f)
        elif mn in ("INX", "INY", "DEX", "DEY"):
            reg = "X" if mn[2] == "X" else "Y"
            d = "+ 1" if mn[0] == "I" else "- 1"
            out += split(x, "XF", lambda w: [f"{reg} = (uint16_t)(({reg} {d}) & {mask(w)}); NZ{w}({reg});"])
        elif mn in ("TAX", "TAY"):
            reg = "X" if mn[2] == "X" else "Y"
            out += split(x, "XF", lambda w: [f"{reg} = (uint16_t)(A & {mask(w)}); NZ{w}({reg});"])
        elif mn in ("TXA", "TYA"):
            reg = "X" if mn[1] == "X" else "Y"
            out += split(m, "M", lambda w: [f"{set_a(w, reg)} NZ{w}({reg});"])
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
            if dz:
                out.append(f"UM_DZERO({h6(a)});")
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
            if dz:
                out.append(f"UM_DZERO({h6(a)});")
        elif mn == "PHK":
            out.append("PUSH8(PB);")
        elif mn == "PEA":
            out.append(f"PUSH16({h4(o[0] | (o[1] << 8))});")
        elif mn == "PEI":
            if dz:
                out.append(f"PUSH16(ZRD16(0x{o[0]:02X}u));")
            else:
                out.append(f"ea = (uint16_t)(D + {h2(o[0])}); PUSH16(ZRD16(ea));")
        elif mn == "PER":
            rel = struct.unpack("<h", o)[0]
            out.append(f"PUSH16({h4((pc16 + length + rel) & 0xFFFF)});")
        elif mn in ("REP", "SEP"):
            # Only the named flags change. SEP #$10 clears the index high
            # bytes; in emulation mode M and X stay set.
            val = 0 if mn == "REP" else 1
            parts = []
            if o[0] & 0x80 or o[0] & 0x02:
                n_expr = ("XL_N()" if not o[0] & 0x80 else str(val))
                z_expr = ("XL_Z()" if not o[0] & 0x02 else str(val))
                parts.append(f"NZ = XL_NZ_FROM({n_expr}, {z_expr});")
            for bit, name in ((0x40, "V"), (0x20, "M"), (0x10, "XF"), (0x08, "DF"), (0x04, "IF"), (0x01, "C")):
                if o[0] & bit:
                    parts.append(f"{name} = {val};")
            # Emulation mode never outlasts reset: both XCEs are SEI/CLC/XCE
            # (80:8000, 00:FFA5), so REP #$30 needs no E test (xlat.h XL_XCE
            # traps in host builds if E is ever set).
            if mn == "SEP" and o[0] & 0x10:
                parts.append("X &= 0xFF; Y &= 0xFF;")
            out.append(" ".join(parts) if parts else ";")
        elif mn in ("CLC", "SEC", "CLI", "SEI", "CLD", "SED", "CLV"):
            var = {"C": "C", "I": "IF", "D": "DF", "V": "V"}[mn[2]]
            out.append(f"{var} = {1 if mn[0] == 'S' else 0};")
        elif mn == "XCE":
            out.append(f"XL_XCE({h6(a)});")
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
            if self.site_copy is not None:
                out.append(f"goto {self.site_copy}L_{(a & 0xFF0000) | (o[0] | (o[1] << 8)):06X};")
            else:
                out.append(self.call(a, (a & 0xFF0000) | (o[0] | (o[1] << 8)),
                                     (a & 0xFF0000) | ((pc16 + 3) & 0xFFFF)))
        elif mn == "JSL":
            t = o[0] | (o[1] << 8) | (o[2] << 16)
            out.append(f"PUSH8(PB); PUSH16({h4((pc16 + 3) & 0xFFFF)});")
            if self.site_copy is not None:
                out.append(f"PB = {h2(t >> 16)}; goto {self.site_copy}L_{t & 0x7FFFFF:06X};")
            else:
                out.append(self.call(a, t & 0x7FFFFF, (a & 0xFF0000) | ((pc16 + 4) & 0xFFFF),
                                     set_pb=t >> 16))
        elif mn == "JMP" and mode == "ind":
            out.append(f"pc = ((uint32_t) PB << 16) | um_rd16z({h4(o[0] | (o[1] << 8))}); goto dispatch;")
        elif mn == "JMP" and mode == "iax":
            out.append(f"pc = ((uint32_t) PB << 16) | um_rd16(((uint32_t) PB << 16) | (uint16_t)({h4(o[0] | (o[1] << 8))} + X)); goto dispatch;")
        elif mn == "JSR" and mode == "iax":
            out.append(f"PUSH16({h4((pc16 + 2) & 0xFFFF)});")
            out.append(f"pc = ((uint32_t) PB << 16) | um_rd16(((uint32_t) PB << 16) | (uint16_t)({h4(o[0] | (o[1] << 8))} + X));")
            ret = (a & 0xFF0000) | ((pc16 + 3) & 0xFFFF)
            cont = self.call_cont(ret) if NESTED_CALLS else None
            if cont is None:
                out.append("goto dispatch;")
            else:
                # A nested call through the table (call): um_nest finds the
                # callee's block as the run loop would.
                self.nested_sites += 1
                out.append(f"XL_SAVE(); {{ uint32_t xl_r = um_ncall(pc, 0x{ret:06X}u); "
                           f"if (!xl_r) {{ XL_RELOAD(); goto {cont}; }} return xl_r; }}")
        elif mn == "JML" and mode == "ial":
            out.append(f"pc = um_rd24z({h4(o[0] | (o[1] << 8))}); PB = (uint8_t)(pc >> 16); goto dispatch;")
        # An inline copy returns by goto when the pulled address is its call
        # site's. Blocks are named by address with banks $80-$FF folded to
        # $00-$7F, and the game runs in $80-$82, so the bank test folds PB too
        # (it compared PB with the folded bank until 2026-11-16, and no copy
        # ever returned by goto in those banks).
        # Every other return goes to the chunk's return switch (xl_rts /
        # xl_rtl, Emitter.return_switch): a return to a call site in this
        # chunk continues by goto, any other leaves for the run loop.
        elif mn == "RTS" and self.ctx is not None and self.ctx["kind"] == "JSR":
            c = self.ctx
            out.append(f"v = PULL16(); if (v == {h4(c['pushed'])} && (PB & 0x7F) == {h2(c['bank'])}) {{ {c['back']} }} "
                       f"goto xl_rts;")
        elif mn == "RTL" and self.ctx is not None and self.ctx["kind"] == "JSL":
            c = self.ctx
            out.append(f"v = PULL16(); PB = PULL8(); if (v == {h4(c['pushed'])} && (PB & 0x7F) == {h2(c['bank'])}) {{ {c['back']} }} "
                       f"goto xl_rtl;")
        elif mn == "RTS":
            out.append("v = PULL16(); goto xl_rts;")
        elif mn == "RTL":
            out.append("v = PULL16(); PB = PULL8(); goto xl_rtl;")
        elif mn == "RTI":
            out.append("XL_SETP(PULL8()); v = PULL16(); PB = PULL8(); pc = ((uint32_t) PB << 16) | v; goto dispatch;")
        elif mn in ("BRK", "COP", "STP", "WAI"):
            out.append(f"XL_SAVE(); return 0x{a:06X}u | UM_EXIT_TRAP;")
        else:
            raise NotImplementedError(f"{a:06X} {mn} {mode}")
        return out

    # -- loop idioms ---------------------------------------------------------
    def idiom(self, a):
        """C for a whole loop at `a`, or None.

        STA abs,X / INX (k times) / DEY / BNE back to the STA, with M known
        and 16-bit index registers (80:905C clears the OAM-slot table
        $1BE0,X this way, ~100 times a frame in play; ref exec_hist). Does
        every iteration in one C loop: the same stores in the same order
        (all-low-RAM in one test, otherwise each through the bus as the
        instruction would), X advanced k per iteration with 16-bit wrap,
        Y = 0 and N/Z from DEY's zero result; C and V are untouched by the
        loop. A DEY from 0 goes round 65536 times, as the CPU would.
        """
        off, op, length = self.insts[a]
        mn, mode = D.OPS[op]
        if mn != "STA" or mode != "abx":
            return None
        m, x = self.mx(a)
        if m is None or x is None or x != 0:
            return None
        o = self.rom[off + 1:off + length]
        base = o[0] | (o[1] << 8)
        cur = (a & 0xFF0000) | ((a + length) & 0xFFFF)
        k = 0
        while cur in self.insts and D.OPS[self.insts[cur][1]][0] == "INX" and self.mx(cur)[1] == 0:
            k += 1
            cur = (cur & 0xFF0000) | ((cur + 1) & 0xFFFF)
        if k == 0 or cur not in self.insts or D.OPS[self.insts[cur][1]][0] != "DEY" or self.mx(cur)[1] != 0:
            return None
        bne = (cur & 0xFF0000) | ((cur + 1) & 0xFFFF)
        if bne not in self.insts:
            return None
        boff, bop, blen = self.insts[bne]
        if D.OPS[bop][0] != "BNE":
            return None
        rel = struct.unpack("b", self.rom[boff + 1:boff + 2])[0]
        if (a & 0xFFFF) != ((bne & 0xFFFF) + 2 + rel) & 0xFFFF:
            return None
        after = (bne & 0xFF0000) | ((bne + 2) & 0xFFFF)
        w = 8 if m else 16
        fast = (f"um_wram[{h4(base)} + X] = (uint8_t) A;" if w == 8 else
                f"um_wram[{h4(base)} + X] = (uint8_t) A; um_wram[{h4(base)} + X + 1] = (uint8_t)(A >> 8);")
        slow = (f"um_wr8(((((uint32_t) DB << 16) | {h4(base)}) + X) & 0xFFFFFF, (uint8_t) A);" if w == 8 else
                f"um_wr16(((((uint32_t) DB << 16) | {h4(base)}) + X) & 0xFFFFFF, A);")
        # 16-bit stores at an even stride: one halfword store each where
        # the first is aligned (each RAM write is dear on the console), the
        # same bytes as the two byte stores (xlat.h UM_LE16).
        half = []
        if w == 16 and k % 2 == 0:
            half = [
                f"    if (!((unsigned long) &um_wram[{h4(base)} + X] & 1ul)) {{",
                f"      um_u16a *xl_p = (um_u16a *) (void *) &um_wram[{h4(base)} + X]; uint16_t xl_v = UM_LE16(A);",
                f"      for (xl_i = 0; xl_i < xl_n; ++xl_i, xl_p += {k // 2}) *xl_p = xl_v;",
                f"      X = (uint16_t)(X + {k}u * xl_n);",
                "    } else",
            ]
        return [
            f"// idiom: STA ${base:04X},X / INX x{k} / DEY / BNE, all iterations (recomp65816.py idiom)",
            "{ uint32_t xl_n = Y ? Y : 0x10000u, xl_i;",
            f"  if (!(DB & 0x40) && (uint32_t) X + {k}u * (xl_n - 1u) + {h4(base)} < 0x1FFFu) {{",
        ] + half + [
            f"    for (xl_i = 0; xl_i < xl_n; ++xl_i) {{ {fast} X = (uint16_t)(X + {k}); }}",
            "  } else {",
            f"    for (xl_i = 0; xl_i < xl_n; ++xl_i) {{ {slow} X = (uint16_t)(X + {k}); }}",
            "  }",
            f"  Y = 0; NZ16(Y); {self.jump(a, after)} }}",
        ]

    # -- chunks ------------------------------------------------------------
    def hot_instructions(self, addrs):
        """Instructions of the hottest whole blocks, within HOT_INSTS."""
        if HOT_INSTS <= 0 or not os.path.exists(HOT_FILE):
            return set()
        blocks = {}
        cur = None
        for a in addrs:
            if a in self.leaders or cur is None or (a >> 16) != (cur >> 16):
                cur = a
                blocks[cur] = []
            blocks[cur].append(a)
        hot, n = set(), 0
        for line in open(HOT_FILE):
            p = line.split()
            if not p or line.startswith("#"):
                continue
            b = int(p[0], 16)
            if b not in blocks:
                continue
            if n + len(blocks[b]) > HOT_INSTS:
                continue
            hot.update(blocks[b])
            n += len(blocks[b])
        return hot

    def callee_region(self, t):
        """Instructions of the routine at t, followed from t up to its returns
        (calls continue at their return point), or None when it cannot be
        copied: other exits, a stack switch, the frame hook, a replaced
        routine, the fill-loop idiom, the D != 0 range, another bank, or more
        than INLINE_REGION instructions."""
        seen, stack = set(), [t]
        while stack:
            a = stack.pop()
            if a in seen:
                continue
            if a not in self.insts or (a >> 16) != (t >> 16):
                return None
            if a in HOOKS or a in REPLACED or a in HAND or D_NONZERO[0] <= a <= D_NONZERO[1] or a == 0x00905C:
                return None
            seen.add(a)
            if len(seen) > INLINE_REGION:
                return None
            off, op, length = self.insts[a]
            mn, mode = D.OPS[op]
            o = self.rom[off + 1:off + length]
            bank = a & 0xFF0000
            nxt = bank | ((a + length) & 0xFFFF)
            if mn in ("RTS", "RTL"):
                continue
            if mn in ("RTI", "BRK", "COP", "STP", "WAI", "TCS", "TXS", "XCE"):
                return None
            if mn in ("JSR", "JSL"):
                if mode not in ("abs", "abl"):
                    return None
                stack.append(nxt)
                continue
            if mn in ("JMP", "JML"):
                if mode != "abs":
                    return None
                stack.append(bank | (o[0] | (o[1] << 8)))
                continue
            if mn == "BRA":
                stack.append(bank | ((a + length + struct.unpack("b", o)[0]) & 0xFFFF))
                continue
            if mn == "BRL":
                stack.append(bank | ((a + length + struct.unpack("<h", o)[0]) & 0xFFFF))
                continue
            if mn in BRANCH:
                stack.append(bank | ((a + length + struct.unpack("b", o)[0]) & 0xFFFF))
            stack.append(nxt)
        return seen

    def plan_inlines(self, chunks):
        """chunk index -> [(site, callee, region, prefix)]"""
        plan = {}
        if not os.path.exists(HOT_FILE) or INLINE_HOT_BLOCKS <= 0:
            return plan
        hot_blocks = []
        for line in open(HOT_FILE):
            p = line.split()
            if p and not line.startswith("#"):
                hot_blocks.append(int(p[0], 16))
        hot_blocks = set(hot_blocks[:INLINE_HOT_BLOCKS])
        leaders_sorted = sorted(self.leaders)
        import bisect
        regions = {}
        used = {}
        for a in sorted(self.insts):
            off, op, length = self.insts[a]
            mn, mode = D.OPS[op]
            if not ((mn == "JSR" and mode == "abs") or mn == "JSL"):
                continue
            k = bisect.bisect_right(leaders_sorted, a) - 1
            if k < 0 or leaders_sorted[k] not in hot_blocks:
                continue
            o = self.rom[off + 1:off + length]
            t = ((a & 0xFF0000) | (o[0] | (o[1] << 8))) if mn == "JSR" else ((o[0] | (o[1] << 8) | (o[2] << 16)) & 0x7FFFFF)
            if t not in regions:
                regions[t] = self.callee_region(t)
            region = regions[t]
            if region is None or a in region:
                continue
            c = self.chunk_of[a]
            if used.get(c, 0) + len(region) > INLINE_CHUNK_INSTS:
                continue
            used[c] = used.get(c, 0) + len(region)
            lst = plan.setdefault(c, [])
            lst.append((a, t, region, f"I{len(lst)}_"))
        return plan

    def emit_copy(self, site, t, region, prefix):
        """C lines of one inline copy (after the chunk's own code)."""
        off, op, length = self.insts[site]
        mn, _ = D.OPS[op]
        bank = site & 0xFF0000
        ret = bank | ((site + length) & 0xFFFF)
        if ret in self.leaders and self.chunk_of.get(ret) == self.emit_chunk:
            back = f"goto L_{ret:06X};"
        elif ret in self.block_idx:
            c, k = self.block_idx[ret]
            back = f"XL_SAVE(); return UM_DIRECT({c}, {k});"
        else:
            back = f"XL_SAVE(); return ((uint32_t) PB << 16) | {h4(ret & 0xFFFF)};"
        pushed = (site + (2 if mn == "JSR" else 3)) & 0xFFFF
        self.ctx = {"region": region, "prefix": prefix, "kind": mn, "pushed": pushed,
                    "bank": bank >> 16, "back": back}
        lines = [f"\t// inline copy of {t | 0x800000 if t < 0x400000 else t:06X} for the call at "
                 f"{site | 0x800000 if site < 0x400000 else site:06X}"]
        order = sorted(region)
        for idx, a in enumerate(order):
            aoff, aop, alen = self.insts[a]
            amn, amode = D.OPS[aop]
            lines.append(f"{prefix}L_{a:06X}:")
            lines.append(f"\t// {a | 0x800000 if a < 0x400000 else a:06X} {amn}")
            for l in self.inst(a):
                lines.append("\t" + l)
            nxt = (a & 0xFF0000) | ((a + alen) & 0xFFFF)
            if amn not in FLOW_END and (idx == len(order) - 1 or order[idx + 1] != nxt):
                if amn in ("JSR", "JSL"):
                    pass   # the call left the chunk; its return comes back through the run loop
                else:
                    lines.append("\t" + self.jump(a, nxt))
        self.ctx = None
        self.inlined_sites += 1
        self.inlined_insts += len(region)
        return lines

    def return_switch(self, ch, body):
        """C lines of the chunk's return labels, for the RTS and RTL in it.

        xl_rts / xl_rtl take the pulled address in v. A return to a call
        site in this chunk (a block right after a JSR, or a JSL for RTL)
        goes there by goto; any other hands its PC to the dispatch loop as
        every return did before 2026-11-16. Over TASVideos movie 2823M the run loop
        resolved 69 returns a game frame into the chunk that had just
        returned (src/snes/run.c UM_STAT_*), each a chunk exit, a lookup and
        a chunk entry.

        RTS keeps PB, and code runs in a chunk only with its bank in PB
        (banks $80-$FF folded), so the switch tests v alone; host builds
        check the bank (src/snes/xlat.h UM_PBCHECK). RTL pulls PB, so
        xl_rtl tests it. Neither goes by goto when the pull left S above
        um_nest_stop: the address came from a pending nested call's frame,
        and that call's level takes it (src/snes/xlat.h, run.c um_ncall)."""
        out = []
        bank = ch[0] >> 16
        leaders = [a for a in ch if a in self.leaders]
        ret_pc = "(((uint32_t) PB << 16) | (uint16_t)(v + 1))"
        for label, ops, back in (("xl_rts", (0x20, 0xFC), 3), ("xl_rtl", (0x22,), 4)):
            if not any(f"goto {label};" in l for l in body):
                continue
            sites = []
            for r in leaders:
                c = (r & 0xFF0000) | ((r - back) & 0xFFFF)
                if c in self.insts and self.rom[self.insts[c][0]] in ops and self.insts[c][2] == back:
                    sites.append(r)
            out.append(f"{label}:")
            out.append(f"\tUM_BUDGET({ret_pc});")
            if sites:
                if label == "xl_rtl":
                    out.append(f"\tif (S <= um_nest_stop && (PB & 0x7F) == {h2(bank)}) switch (v) {{")
                else:
                    out.append(f"\tUM_PBCHECK({h2(bank)}, {ret_pc});")
                    out.append("\tif (S <= um_nest_stop) switch (v) {")
                for r in sites:
                    out.append(f"\tcase {h4((r - 1) & 0xFFFF)}: goto L_{r:06X};")
                out.append("\t}")
            out.append(f"\tpc = {ret_pc}; XL_SAVE(); return pc;")
            self.return_cases += len(sites)
        return out

    def cut_bank(self, seq):
        """One bank's instructions (address order) in chunks of CHUNK_MIN to
        CHUNK_MAX instructions, each cut at a block start.

        Every transfer between chunks costs a trip through a dispatch loop,
        so each cut goes where the least control flow crosses it: a
        backward branch or jump (a loop) counts CUT_LOOP, a forward one 1,
        a fall-through or a call's return into the next chunk 1, a call
        CUT_CALL (it nests, src/snes/xlat.h). (Weighting each edge by its
        block's cycles in a whole-game profile as well, with calls at 0.6,
        was tried on 2026-11-16: 59.7 nested calls a game frame against
        57.2, the same hot blocks otherwise.) Cutting at the first block
        past 500 instructions, as before 2026-11-16, split hot loops: over
        TASVideos movie 2823M the credits loop 82:D2A8-D2E4 crossed chunks
        326000 times, the collision code at 81:8C1F 106000."""
        # Cuts asked for (CHUNK_CUTS) first, then each piece as below.
        forced = [i for i, a in enumerate(seq)
                  if i and (a | 0x800000 if a < 0x400000 else a) in CHUNK_CUTS and a in self.leaders]
        if forced:
            parts = []
            for lo, hi in zip([0] + forced, forced + [len(seq)]):
                parts += self.cut_bank(seq[lo:hi])
            return parts
        n = len(seq)
        if n <= CHUNK_MAX:
            return [seq]
        index = {a: i for i, a in enumerate(seq)}
        diff = [0.0] * (n + 2)

        def edge(i, j, w):
            lo, hi = min(i, j), max(i, j)
            diff[lo + 1] += w
            diff[hi + 1] -= w

        for i, a in enumerate(seq):
            off, op, length = self.insts[a]
            mn, mode = D.OPS[op]
            o = self.rom[off + 1:off + length]
            bank = a & 0xFF0000
            nxt = bank | ((a + length) & 0xFFFF)
            t = None
            if mn in BRANCH or mn == "BRA":
                t = bank | ((a + length + struct.unpack("b", o)[0]) & 0xFFFF)
            elif mn == "BRL":
                t = bank | ((a + length + struct.unpack("<h", o)[0]) & 0xFFFF)
            elif mn == "JMP" and mode == "abs":
                t = bank | (o[0] | (o[1] << 8))
            if t is not None and t in index:
                edge(i, index[t], CUT_LOOP if t <= a else 1.0)
            if mn == "JSR" and mode == "abs":
                t = bank | (o[0] | (o[1] << 8))
                if t in index:
                    edge(i, index[t], CUT_CALL)
            if mn not in FLOW_END and nxt in index:
                edge(i, index[nxt], 1.0)
        cross = []
        acc = 0.0
        for p in range(n + 1):
            acc += diff[p]
            cross.append(acc)
        parts = []
        start = 0
        while n - start > CHUNK_MAX:
            best = None
            for p in range(start + CHUNK_MIN, min(start + CHUNK_MAX, n - CHUNK_MIN // 2) + 1):
                if seq[p] in self.leaders and (best is None or cross[p] < cross[best]):
                    best = p
            if best is None:   # no block start in the window: the next one
                best = next((p for p in range(start + CHUNK_MAX, n) if seq[p] in self.leaders), n)
            parts.append(seq[start:best])
            start = best
        if start < n:
            parts.append(seq[start:])
        return parts

    def build(self, out_dir):
        addrs = sorted(self.insts)
        hot = self.hot_instructions(addrs)
        self.hot_insts = len(hot)
        chunks = []
        self.hot_chunks = set()

        def form(seq, is_hot):
            # Banks apart, then each bank cut where the least control flow
            # crosses (cut_bank).
            banks = []
            for a in seq:
                if banks and (a >> 16) == (banks[-1][-1] >> 16):
                    banks[-1].append(a)
                else:
                    banks.append([a])
            for b in banks:
                for part in self.cut_bank(b):
                    if is_hot:
                        self.hot_chunks.add(len(chunks))
                    chunks.append(part)

        # Hot blocks first (address order keeps callers near callees), then
        # the rest; both split only where a block starts.
        form([a for a in addrs if a in hot], True)
        form([a for a in addrs if a not in hot], False)
        for want in RAM_CHUNK_ADDRS:
            # Instruction addresses are kept with bank $80 folded to $00.
            hit = [i for i, ch in enumerate(chunks) if (want & 0x7FFFFF) in ch]
            if not hit:
                sys.exit(f"recomp: RAM chunk address {want:06X} is in no chunk")
            self.hot_chunks.add(hit[0])
        for i, ch in enumerate(chunks):
            for a in ch:
                self.chunk_of[a] = i
        for ch in chunks:
            self.leaders.add(ch[0])
        # Dense block numbers per chunk: the chunk function switches on it,
        # and the run loop and direct transfers pass it (src/snes/run.c).
        self.block_idx = {}
        for i, ch in enumerate(chunks):
            k = 0
            for a in ch:
                if a in self.leaders:
                    self.block_idx[a] = (i, k)
                    k += 1

        inline_plan = self.plan_inlines(chunks)

        os.makedirs(out_dir, exist_ok=True)
        for old in glob.glob(os.path.join(out_dir, "recomp_*.c")):
            os.unlink(old)
        table = []
        for i, ch in enumerate(chunks):
            entry_pcs = [a for a in ch if a in self.leaders]
            lines = [f"// {STAMP}", '#include "snes/xlat.h"', '#include "snes/apu.h"',
                     '#include "snes/hand.h"', "",
                     ("UM_HOT " if i in self.hot_chunks else "") + f"uint32_t um_chunk_{i:03d}(uint32_t e)", "{",
                     "\tXL_LOAD();", "\tuint32_t ea, ea2; uint32_t v; uint8_t xl_c; uint16_t xl_lo;",
                     "\t(void) ea; (void) ea2; (void) v; (void) xl_c; (void) xl_lo;",
                     "#ifdef UM_HOST",
                     "\t// Block addresses, for the host-only checks below.",
                     "\tstatic const uint32_t xl_pcs[] = { " + ", ".join(f"0x{a:06X}" for a in entry_pcs) + " };",
                     f"\tuint32_t pc = e < {len(entry_pcs)}u ? xl_pcs[e] : 0;",
                     "#else",
                     "\tuint32_t pc = 0;",
                     "#endif",
                     "\tUM_BUDGET(pc);",
                     "\tUM_DZERO_ENTRY();",
                     "\tswitch (e) {"]
            for a in entry_pcs:
                lines.append(f"\tcase {self.block_idx[a][1]}: goto L_{a:06X};")
            lines += ["\tdefault: XL_SAVE(); return pc | UM_EXIT_MISS;", "\t}"]
            self.emit_chunk = i
            copies = inline_plan.get(i, [])
            copy_of_site = {site: prefix for site, _, _, prefix in copies}
            for idx, a in enumerate(ch):
                off, op, length = self.insts[a]
                mn, mode = D.OPS[op]
                if a in self.leaders:
                    lines.append(f"L_{a:06X}:")
                    # Profile builds note the block for the sampling profiler.
                    lines.append(f"\tUM_PROF_BLOCK({len(self.blocks)});")
                    self.blocks.append(a)
                    if a in HOOKS:
                        lines.append(f"\t{{ int h; XL_SAVE(); h = {HOOKS[a]}({h4(a & 0xFFFF)}); XL_RELOAD(); "
                                     f"if (h) return um_hook_pc; }}")
                    if a in HAND:
                        fn, last = HAND[a]
                        lines.append(f"\t{{ uint32_t xl_h; XL_SAVE(); xl_h = UM_HAND({fn}, 0x{a:06X}u, "
                                     f"0x{last:06X}u); if (xl_h) return xl_h; }}")
                    if a in REPLACED:
                        # Call the C replacement, then return as the
                        # routine's RTL would; registers are unchanged.
                        lines.append(f"\tXL_SAVE(); {REPLACED[a]}(); XL_RELOAD();")
                        lines.append("\tv = PULL16(); PB = PULL8(); pc = ((uint32_t) PB << 16) | (uint16_t)(v + 1); XL_SAVE(); return pc;")
                idiom = self.idiom(a) if a in self.leaders else None
                if idiom:
                    lines += ["\t" + l for l in idiom]
                    self.idioms += 1
                raw = self.rom[off:off + length].hex().upper()
                opd = D.Tracer.operand_text(self.tr, off)
                lines.append(f"\t// {a | 0x800000 if a < 0x400000 else a:06X} {raw:<8} {mn} {opd}")
                # The widths this instruction is translated for, checked at
                # run time in UM_WIDTH_CHECK host builds (src/snes/xlat.h):
                # content no census reached may run it with others.
                wm, wx = self.mx(a)
                wpc = a | 0x800000 if a < 0x400000 else a
                if wm is not None:
                    lines.append(f"\tUM_WCHECK_M(0x{wpc:06X}u, {wm});")
                if wx is not None:
                    lines.append(f"\tUM_WCHECK_X(0x{wpc:06X}u, {wx});")
                self.site_copy = copy_of_site.get(a)
                for l in self.inst(a):
                    lines.append("\t" + l)
                self.site_copy = None
                nxt = (a & 0xFF0000) | ((a + length) & 0xFFFF)
                is_last = idx == len(ch) - 1 or ch[idx + 1] != nxt
                if mn not in FLOW_END and is_last:
                    if nxt in self.block_idx:
                        c, k = self.block_idx[nxt]
                        lines.append(f"\tXL_SAVE(); return UM_DIRECT({c}, {k});")
                    else:
                        lines.append(f"\tXL_SAVE(); return ((uint32_t) PB << 16) | {h4(nxt & 0xFFFF)};")
            for site, t, region, prefix in copies:
                lines += self.emit_copy(site, t, region, prefix)
            lines += self.return_switch(ch, lines)
            lines.append("}")
            with open(os.path.join(out_dir, f"recomp_{i:03d}.c"), "w", newline="\n") as f:
                f.write("\n".join(lines) + "\n")
            table.append((ch[0], ch[-1], i))

        hdr = [f"// {STAMP}", "#ifndef UM_RECOMP_H", "#define UM_RECOMP_H", "#include <stdint.h>"]
        for _, _, i in table:
            hdr.append(f"uint32_t um_chunk_{i:03d}(uint32_t e);")
        hdr += ["typedef struct { uint32_t first, last; uint32_t (*fn)(uint32_t); } um_chunk_t;",
                "static const um_chunk_t um_chunks[] = {"]
        for first, last, i in table:
            hdr.append(f"\t{{ 0x{first:06X}, 0x{last:06X}, um_chunk_{i:03d} }},")
        hdr += ["};", f"#define UM_NCHUNKS {len(table)}"]
        # Every block, by address: chunk and block number (run.c lookup).
        hdr += ["typedef struct { uint32_t addr; uint16_t chunk, e; } um_block_t;",
                "static const um_block_t um_blocks[] = {"]
        for a in sorted(self.block_idx):
            c, k = self.block_idx[a]
            hdr.append(f"\t{{ 0x{a:06X}, {c}, {k} }},")
        hdr += ["};", f"#define UM_NBLOCKS {len(self.block_idx)}", "#endif"]
        # Block numbers for tools/prof_read.py (profile builds sample them).
        with open(os.path.join(out_dir, "blocks.txt"), "w", newline="\n") as f:
            f.write(f"# {STAMP}\n# block address\n")
            for n, a in enumerate(self.blocks):
                f.write(f"{n} {a | 0x800000 if a < 0x400000 else a:06X}\n")
        with open(os.path.join(out_dir, "recomp.h"), "w", newline="\n") as f:
            f.write("\n".join(hdr) + "\n")
        return len(chunks), len(self.insts), len(self.leaders)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("rom", nargs="?")
    ap.add_argument("--out-dir", default=os.path.join(HERE, "..", "src", "um_gen"))
    ap.add_argument("--chunk-insts", type=int, default=CHUNK_INSTS,
                    help="instructions per chunk before a split (code size experiments)")
    ap.add_argument("--hot-insts", type=int, default=HOT_INSTS,
                    help="65816 instructions of hot blocks placed in RAM chunks (0 = none)")
    ap.add_argument("--no-nested-calls", action="store_true",
                    help="calls into other chunks through the run loop (NESTED_CALLS off)")
    args = ap.parse_args()
    rom = open(args.rom, "rb").read() if args.rom else sfc.require().data
    # The ROM as the port runs it: its patches (tools/um_patches.py)
    # include one code operand, a string pointer.
    rom = um_patches.apply(rom)
    entry_files = sorted(glob.glob(os.path.join(HERE, "um_entries*.txt")))
    tr, widths = trace(rom, entry_files)
    em = Emitter(rom, tr, widths)
    globals()["CHUNK_INSTS"] = args.chunk_insts
    globals()["CHUNK_MIN"] = args.chunk_insts * 76 // 100
    globals()["CHUNK_MAX"] = args.chunk_insts * 124 // 100
    if args.no_nested_calls:
        globals()["NESTED_CALLS"] = False
    # UM_RAM_CHUNKS (environment, measurement builds): hex addresses with
    # commas in place of RAM_CHUNK_ADDRS, empty for none, which gives the
    # profile tools/ram_chunks.py ranks fairly (a chunk already in RAM is
    # charged RAM's cheaper fetches there).
    if os.environ.get("UM_RAM_CHUNKS") is not None:
        globals()["RAM_CHUNK_ADDRS"] = {int(a, 16) for a in os.environ["UM_RAM_CHUNKS"].split(",") if a.strip()}
        print(f"recomp: RAM chunks from UM_RAM_CHUNKS: {sorted(hex(a) for a in RAM_CHUNK_ADDRS)}")
    globals()["HOT_INSTS"] = args.hot_insts
    nch, ninst, nlead = em.build(args.out_dir)
    mixed = sum(1 for ws in widths.values() if len({m for m, x in ws}) > 1 or len({x for m, x in ws}) > 1)
    print(f"recomp: {ninst} instructions, {nlead} blocks, {nch} chunks, "
          f"{mixed} instructions with run-time width tests, "
          f"{len(set(tr.warnings))} tracer warnings, {em.idioms} loop idioms, "
          f"N/Z dropped at {em.flags_dropped} instructions, "
          f"{em.hot_insts} hot instructions in {len(em.hot_chunks)} RAM chunks, "
          f"{em.inlined_sites} calls inlined ({em.inlined_insts} instructions copied), "
          f"{em.return_cases} return-switch cases, {em.nested_sites} nested calls, "
          f"{em.binary_only} ADC/SBC binary-only ({len(em.decimal)} instructions in decimal windows), "
          f"data bank proved at {sum(1 for v in em.dbk.values() if v is not None)} of {len(em.insts)} "
          f"instructions ({em.db_clean_callees} routines keep it)")


if __name__ == "__main__":
    main()
