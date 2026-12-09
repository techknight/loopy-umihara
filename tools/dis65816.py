#!/usr/bin/env python3
# Umihara Kawase for the Casio Loopy
# Copyright (C) 2026 Derek Quenneville
# SPDX-License-Identifier: GPL-2.0-or-later
"""Tracing 65816 disassembler for LoROM SNES images (from LoopyPuzzleBobble;
used here for Umihara Kawase, 1 MB LoROM).

Recursive-descent tracer: follows control flow from entry points, tracking
M/X width flags (SEP/REP/XCE/PLP-fork) so immediate operand sizes stay
correct.  Static pointers (JMP (abs) with the pointer in ROM) are resolved;
computed jumps are reported for manual entry addition.

Usage:
  python dis65816.py ROM [--entry BB:AAAA[:e|:mx=MX]]...
                         [--table BB:AAAA:N[:long][:mx=MX]]...
                         [--out listing.txt] [--report routines.txt]
                         [--min-gap N] [--grep REGEX]

Default entry: RESET vector, emulation mode.  Addresses are 24-bit SNES
(bank:addr); file offsets shown alongside.  Known data anchors are fenced
off so a bad pointer can't smear the listing.

--report writes the coverage report: every routine reached (callers,
instructions, bytes) and every unreached ROM range outside the anchors.
tools/cited.py diffs that against the routines the docs cite, which is
how unread code is found rather than noticed.  The game's own task is
not necessarily reachable from RESET, so entries (NMI, IRQ, tables found
by reading) are listed in tools/um_entries.txt. The canonical run is

  python3 tools/dis65816.py ROM --entries tools/um_entries.txt \\
      --out build/um.lst --report build/um_routines.txt
  python3 tools/cited.py build/um_routines.txt docs/*.md
"""
import argparse, struct, sys, re
from collections import defaultdict

# ---------------------------------------------------------------- opcode table
# mode -> operand byte count (None = depends on flags)
MODES = {
    'imp':0,'acc':0,'imm8':1,'immM':None,'immX':None,
    'dp':1,'dpx':1,'dpy':1,'idp':1,'idx':1,'idy':1,'idl':1,'idly':1,
    'sr':1,'isry':1,
    'abs':2,'abx':2,'aby':2,'ind':2,'iax':2,'ial':2,
    'abl':3,'ablx':3,
    'rel8':1,'rel16':2,'blk':2,'pea':2,'pei':1,
}

OPS = {}
def _op(code, mn, mode): OPS[code] = (mn, mode)
_t = """
00 BRK imm8|01 ORA idx|02 COP imm8|03 ORA sr|04 TSB dp|05 ORA dp|06 ASL dp|07 ORA idl
08 PHP imp|09 ORA immM|0A ASL acc|0B PHD imp|0C TSB abs|0D ORA abs|0E ASL abs|0F ORA abl
10 BPL rel8|11 ORA idy|12 ORA idp|13 ORA isry|14 TRB dp|15 ORA dpx|16 ASL dpx|17 ORA idly
18 CLC imp|19 ORA aby|1A INC acc|1B TCS imp|1C TRB abs|1D ORA abx|1E ASL abx|1F ORA ablx
20 JSR abs|21 AND idx|22 JSL abl|23 AND sr|24 BIT dp|25 AND dp|26 ROL dp|27 AND idl
28 PLP imp|29 AND immM|2A ROL acc|2B PLD imp|2C BIT abs|2D AND abs|2E ROL abs|2F AND abl
30 BMI rel8|31 AND idy|32 AND idp|33 AND isry|34 BIT dpx|35 AND dpx|36 ROL dpx|37 AND idly
38 SEC imp|39 AND aby|3A DEC acc|3B TSC imp|3C BIT abx|3D AND abx|3E ROL abx|3F AND ablx
40 RTI imp|41 EOR idx|42 WDM imm8|43 EOR sr|44 MVP blk|45 EOR dp|46 LSR dp|47 EOR idl
48 PHA imp|49 EOR immM|4A LSR acc|4B PHK imp|4C JMP abs|4D EOR abs|4E LSR abs|4F EOR abl
50 BVC rel8|51 EOR idy|52 EOR idp|53 EOR isry|54 MVN blk|55 EOR dpx|56 LSR dpx|57 EOR idly
58 CLI imp|59 EOR aby|5A PHY imp|5B TCD imp|5C JML abl|5D EOR abx|5E LSR abx|5F EOR ablx
60 RTS imp|61 ADC idx|62 PER rel16|63 ADC sr|64 STZ dp|65 ADC dp|66 ROR dp|67 ADC idl
68 PLA imp|69 ADC immM|6A ROR acc|6B RTL imp|6C JMP ind|6D ADC abs|6E ROR abs|6F ADC abl
70 BVS rel8|71 ADC idy|72 ADC idp|73 ADC isry|74 STZ dpx|75 ADC dpx|76 ROR dpx|77 ADC idly
78 SEI imp|79 ADC aby|7A PLY imp|7B TDC imp|7C JMP iax|7D ADC abx|7E ROR abx|7F ADC ablx
80 BRA rel8|81 STA idx|82 BRL rel16|83 STA sr|84 STY dp|85 STA dp|86 STX dp|87 STA idl
88 DEY imp|89 BIT immM|8A TXA imp|8B PHB imp|8C STY abs|8D STA abs|8E STX abs|8F STA abl
90 BCC rel8|91 STA idy|92 STA idp|93 STA isry|94 STY dpx|95 STA dpx|96 STX dpy|97 STA idly
98 TYA imp|99 STA aby|9A TXS imp|9B TXY imp|9C STZ abs|9D STA abx|9E STZ abx|9F STA ablx
A0 LDY immX|A1 LDA idx|A2 LDX immX|A3 LDA sr|A4 LDY dp|A5 LDA dp|A6 LDX dp|A7 LDA idl
A8 TAY imp|A9 LDA immM|AA TAX imp|AB PLB imp|AC LDY abs|AD LDA abs|AE LDX abs|AF LDA abl
B0 BCS rel8|B1 LDA idy|B2 LDA idp|B3 LDA isry|B4 LDY dpx|B5 LDA dpx|B6 LDX dpy|B7 LDA idly
B8 CLV imp|B9 LDA aby|BA TSX imp|BB TYX imp|BC LDY abx|BD LDA abx|BE LDX aby|BF LDA ablx
C0 CPY immX|C1 CMP idx|C2 REP imm8|C3 CMP sr|C4 CPY dp|C5 CMP dp|C6 DEC dp|C7 CMP idl
C8 INY imp|C9 CMP immM|CA DEX imp|CB WAI imp|CC CPY abs|CD CMP abs|CE DEC abs|CF CMP abl
D0 BNE rel8|D1 CMP idy|D2 CMP idp|D3 CMP isry|D4 PEI pei|D5 CMP dpx|D6 DEC dpx|D7 CMP idly
D8 CLD imp|D9 CMP aby|DA PHX imp|DB STP imp|DC JML ial|DD CMP abx|DE DEC abx|DF CMP ablx
E0 CPX immX|E1 SBC idx|E2 SEP imm8|E3 SBC sr|E4 CPX dp|E5 SBC dp|E6 INC dp|E7 SBC idl
E8 INX imp|E9 SBC immM|EA NOP imp|EB XBA imp|EC CPX abs|ED SBC abs|EE INC abs|EF SBC abl
F0 BEQ rel8|F1 SBC idy|F2 SBC idp|F3 SBC isry|F4 PEA pea|F5 SBC dpx|F6 INC dpx|F7 SBC idly
F8 SED imp|F9 SBC aby|FA PLX imp|FB XCE imp|FC JSR iax|FD SBC abx|FE INC abx|FF SBC ablx
"""
for line in _t.strip().splitlines():
    for cell in line.split('|'):
        c, mn, mode = cell.split()
        _op(int(c, 16), mn, mode)
assert len(OPS) == 256

# --------------------------------------------------------------- LoROM mapping
def snes_to_file(addr24, romlen):
    bank = (addr24 >> 16) & 0x7F
    a = addr24 & 0xFFFF
    if bank in (0x7E, 0x7F):
        return None
    if a < 0x8000:
        # bank 40-6F low half maps ROM in some carts; not on this 512KB board
        return None
    off = bank * 0x8000 + (a - 0x8000)
    return off if off < romlen else None

def file_to_snes(off):
    return ((off // 0x8000) << 16) | 0x8000 | (off % 0x8000)

# ------------------------------------------------------------------- the tracer
def load_widths(path):
    """tools/um_widths.txt: "START END MX" ranges (normalised addresses) of
    instructions and the M/X widths they ran with in the execution census.
    Returns {addr: (m, x)}."""
    known = {}
    for line in open(path):
        p = line.split('#', 1)[0].split()
        if len(p) != 3:
            continue
        s, e, mx = int(p[0], 16), int(p[1], 16), p[2]
        for a in range(s, e + 1):
            known[a] = (int(mx[0]), int(mx[1]))
    return known


class Tracer:
    def __init__(self, rom, data_ranges=(), known_mx=None):
        self.rom = rom
        # Widths seen at run time (load_widths); where an address has one,
        # the trace uses it instead of what it inferred, so code after a
        # PLP or reached with the other width decodes the way it runs.
        self.known_mx = known_mx or {}
        self.data_ranges = list(data_ranges)     # (start_off, end_off, name)
        self.insts = {}     # file off -> (addr24, opcode, length, m, x)
        self.owner = {}     # every code byte off -> inst start off
        self.labels = {}    # addr24(normalized bank) -> set of kinds
        self.callers = defaultdict(set)
        # Targets of jump tables found here (JSR/JMP (tbl,X)): reached
        # through an indirect transfer, never only along a static edge.
        self.table_targets = set()
        self.unresolved = []   # (addr24 of inst, text)
        self.warnings = []
        self.work = []
        # Jump tables whose length was read from the code that indexes them
        # ("bound BB:AAAA:N" in an entry file): table address (bank folded)
        # -> entries. The walk below stops at code only when that code is a
        # table target, and over-reads a table followed by other code.
        self.table_bounds = {}

    def in_data(self, off):
        return any(s <= off < e for s, e, _ in self.data_ranges)

    def add_entry(self, addr24, m=1, x=1, e=1, kind='entry'):
        self.labels.setdefault(addr24 & 0x7FFFFF, set()).add(kind)
        self.work.append((addr24, m, x, e))

    def label(self, addr24, kind):
        self.labels.setdefault(addr24 & 0x7FFFFF, set()).add(kind)

    def run(self):
        visited = set()
        while self.work:
            addr24, m, x, e = self.work.pop()
            self.trace_flow(addr24, m, x, e, visited)

    def trace_flow(self, addr24, m, x, e, visited):
        rom = self.rom
        carry = None   # last known carry, only for SEC/CLC->XCE peephole
        while True:
            off = snes_to_file(addr24, len(rom))
            if off is None:
                self.warnings.append(f'flow left ROM at {addr24:06X}')
                return
            if self.in_data(off):
                self.warnings.append(f'flow entered data anchor at {addr24:06X}')
                return
            if e == 0 and (addr24 & 0x7FFFFF) in self.known_mx:
                m, x = self.known_mx[addr24 & 0x7FFFFF]
            key = (addr24 & 0x7FFFFF, m, x, e)
            if key in visited and off in self.insts:
                return
            visited.add(key)
            op = rom[off]
            mn, mode = OPS[op]
            n = MODES[mode]
            if n is None:                      # width depends on flags
                flag = m if mode == 'immM' else x
                if e == 1:
                    flag = 1
                if flag is None:               # fork both widths
                    self.work.append((addr24, 0 if mode=='immM' else m,
                                       x if mode=='immM' else 0, e))
                    self.work.append((addr24, 1 if mode=='immM' else m,
                                       x if mode=='immM' else 1, e))
                    return
                n = 1 if flag else 2
            length = 1 + n
            end = off + length
            if end > len(rom):
                self.warnings.append(f'inst ran off ROM at {addr24:06X}')
                return
            prev = self.insts.get(off)
            if prev and prev[2] != length:
                self.warnings.append(
                    f'length conflict at {addr24:06X}: {prev[2]} vs {length}')
            self.insts[off] = (addr24, op, length, m, x)
            for i in range(off, end):
                self.owner.setdefault(i, off)
            opnd = rom[off+1:end]
            pc16 = (addr24 & 0xFFFF)
            bank = addr24 & 0xFF0000
            nxt = bank | ((pc16 + length) & 0xFFFF)

            # ---- flag effects / control flow
            if mn == 'SEP':
                v = opnd[0]
                if v & 0x20: m = 1
                if v & 0x10: x = 1
                if v & 0x01: carry = 1
            elif mn == 'REP':
                v = opnd[0]
                if v & 0x20: m = 0 if e == 0 else m
                if v & 0x10: x = 0 if e == 0 else x
                if v & 0x01: carry = 0
            elif mn == 'SEC': carry = 1
            elif mn == 'CLC': carry = 0
            elif mn == 'XCE':
                if carry == 0: e = 0
                elif carry == 1: e, m, x = 1, 1, 1
                else:
                    self.warnings.append(f'XCE with unknown carry at {addr24:06X}')
                    e = 0   # assume native; overwhelmingly the common case
                carry = None
            elif mn == 'PLP':
                m = x = None if e == 0 else 1
            elif mn in ('RTS','RTL','RTI','STP','BRK','COP'):
                if mn in ('BRK','COP'):
                    self.warnings.append(f'{mn} hit at {addr24:06X} (mis-trace?)')
                return
            elif mn in ('JMP','JML','BRA','BRL'):
                t = self.jump_target(mn, mode, opnd, bank, pc16, length)
                if t is None:
                    self.record_indirect(addr24, mn, mode, opnd, bank, m, x, e)
                    return
                self.label(t, 'loc')
                addr24 = t
                continue
            elif mn in ('JSR','JSL'):
                t = self.jump_target(mn, mode, opnd, bank, pc16, length)
                if t is None:
                    self.record_indirect(addr24, mn, mode, opnd, bank, m, x, e)
                else:
                    self.label(t, 'sub')
                    self.callers[t & 0x7FFFFF].add(addr24)
                    self.work.append((t, m, x, e))
                addr24 = nxt
                continue
            elif mode == 'rel8' and mn != 'BRA':
                t = bank | ((pc16 + length + struct.unpack('b', opnd)[0]) & 0xFFFF)
                self.label(t, 'loc')
                self.work.append((t, m, x, e))
            addr24 = nxt

    def jump_target(self, mn, mode, opnd, bank, pc16, length):
        if mode == 'abs':                       # JMP/JSR absolute, same bank
            return bank | struct.unpack('<H', opnd)[0]
        if mode == 'abl':                       # JML/JSL long
            return opnd[0] | (opnd[1] << 8) | (opnd[2] << 16)
        if mode == 'rel8':
            return bank | ((pc16 + length + struct.unpack('b', opnd)[0]) & 0xFFFF)
        if mode == 'rel16':
            return bank | ((pc16 + length + struct.unpack('<h', opnd)[0]) & 0xFFFF)
        if mode in ('ind', 'ial'):              # pointer in bank 0
            ptr = struct.unpack('<H', opnd)[0]
            poff = snes_to_file(ptr, len(self.rom))
            if poff is not None:                # pointer lives in ROM: resolve
                if mode == 'ind':
                    return bank | struct.unpack('<H', self.rom[poff:poff+2])[0]
                return (self.rom[poff] | (self.rom[poff+1] << 8)
                        | (self.rom[poff+2] << 16))
            return None
        return None                             # iax: needs X

    def record_indirect(self, addr24, mn, mode, opnd, bank, m=0, x=0, e=0):
        tgt = struct.unpack('<H', opnd)[0] if len(opnd) >= 2 else opnd[0]
        self.unresolved.append(
            (addr24, f'{mn} {mode} table/ptr at {bank>>16:02X}:{tgt:04X}'))
        if mode == 'iax':
            self.enum_jump_table(addr24, bank, tgt, m, x, e)

    def enum_jump_table(self, addr24, bank, tbl16, m=0, x=0, e=0):
        """JSR/JMP (tbl,X): if tbl is in ROM, enumerate 16-bit entries.
        Table size bound: entries until min(entry) when the table abuts its
        own code (common inline layout), else a hard cap."""
        off = snes_to_file(bank | tbl16, len(self.rom))
        if off is None:
            return
        bound = self.table_bounds.get((bank | tbl16) & 0x7FFFFF)
        entries, lo = [], 0x10000
        for i in range(64 if bound is None else bound):
            if bound is not None:
                entries.append(struct.unpack_from('<H', self.rom, off + 2 * i)[0])
                continue
            if off + 2 * i + 2 > len(self.rom):
                break
            v = struct.unpack_from('<H', self.rom, off + 2 * i)[0]
            here = tbl16 + 2 * i
            if here >= lo:                      # walked into pointed-to code
                break
            if v < 0x8000:
                break
            entries.append(v)
            lo = min(lo, v)
        for v in entries:
            t = bank | v
            self.label(t, 'sub')
            self.table_targets.add(t & 0x7FFFFF)
            self.callers[t & 0x7FFFFF].add(addr24)
            self.work.append((t, m, x, e))
        if entries:
            self.unresolved.append(
                (addr24, f'  -> table {bank>>16:02X}:{tbl16:04X}: '
                         f'{len(entries)} entries resolved'))

    # ---------------------------------------------------------------- listing
    def operand_text(self, off):
        addr24, op, length, m, x = self.insts[off]
        mn, mode = OPS[op]
        o = self.rom[off+1:off+length]
        bank = addr24 & 0xFF0000
        pc16 = addr24 & 0xFFFF
        def lbl(t):
            t &= 0x7FFFFF
            if t in self.labels:
                kind = 'sub' if 'sub' in self.labels[t] else 'loc'
                return f'{kind}_{t:06X}'
            return None
        if mode in ('imp','acc'): return ''
        if mode == 'imm8': return f'#${o[0]:02X}'
        if mode in ('immM','immX'):
            return f'#${o[0]:02X}' if length == 2 else f'#${o[0]|(o[1]<<8):04X}'
        if mode in ('dp','pei'): return f'${o[0]:02X}'
        if mode == 'dpx': return f'${o[0]:02X},X'
        if mode == 'dpy': return f'${o[0]:02X},Y'
        if mode == 'idp': return f'(${o[0]:02X})'
        if mode == 'idx': return f'(${o[0]:02X},X)'
        if mode == 'idy': return f'(${o[0]:02X}),Y'
        if mode == 'idl': return f'[${o[0]:02X}]'
        if mode == 'idly': return f'[${o[0]:02X}],Y'
        if mode == 'sr': return f'${o[0]:02X},S'
        if mode == 'isry': return f'(${o[0]:02X},S),Y'
        if mode == 'blk': return f'${o[1]:02X},${o[0]:02X}'   # MVN dst,src order: opnd = dst? (bytes: dst is second) -> printed src,dst? use canonical: MVN srcbk,dstbk = operand bytes [dst][src]
        a16 = o[0] | (o[1] << 8) if len(o) >= 2 else 0
        if mode in ('abs','pea'):
            t = lbl(bank | a16) if mn in ('JSR','JMP') else None
            return t or f'${a16:04X}'
        if mode == 'abx': return f'${a16:04X},X'
        if mode == 'aby': return f'${a16:04X},Y'
        if mode == 'ind': return f'(${a16:04X})'
        if mode == 'iax': return f'(${a16:04X},X)'
        if mode == 'ial': return f'[${a16:04X}]'
        if mode in ('abl','ablx'):
            a24 = o[0] | (o[1] << 8) | (o[2] << 16)
            t = lbl(a24) if mn in ('JSL','JML') else None
            s = t or f'${a24:06X}'
            return s + (',X' if mode == 'ablx' else '')
        if mode == 'rel8':
            t = bank | ((pc16 + length + struct.unpack('b', o)[0]) & 0xFFFF)
            return lbl(t) or f'${t & 0xFFFF:04X}'
        if mode == 'rel16':
            t = bank | ((pc16 + length + struct.unpack('<h', o)[0]) & 0xFFFF)
            return lbl(t) or f'${t & 0xFFFF:04X}'
        return '???'

    def listing(self):
        out = []
        last_end = None
        for off in sorted(self.insts):
            addr24, op, length, m, x = self.insts[off]
            if last_end is not None and off > last_end:
                out.append(f'; ------- gap {off - last_end} bytes -------')
            if last_end is not None and off < last_end:
                out.append('; (overlapping decode)')
            last_end = off + length
            key = addr24 & 0x7FFFFF
            if key in self.labels:
                kind = 'sub' if 'sub' in self.labels[key] else 'loc'
                out.append(f'{kind}_{key:06X}:')
            raw = self.rom[off:off+length].hex().upper()
            mn, mode = OPS[op]
            mx = ('' if m is None else str(m)) + ('' if x is None else str(x))
            out.append(f'  {addr24>>16:02X}:{addr24&0xFFFF:04X} {raw:<12} '
                       f'{mn} {self.operand_text(off):<24} ; o={off:05X} mx={mx}')
        return '\n'.join(out)

    # ----------------------------------------------------------------- report
    def report(self, min_gap=32):
        """Coverage report: every routine the trace reached (with how many
        sites call it and how much code sits under its label), and every
        stretch of ROM the trace never entered that is not a declared data
        anchor.  The first list is what tools/cited.py diffs against the
        docs; the second is where unread code hides."""
        rom = self.rom
        out = []
        subs = sorted(a for a, k in self.labels.items() if 'sub' in k)
        # Attribute each instruction to the nearest sub label above it
        # (loc labels do not start a new block).
        blocks = defaultdict(lambda: [0, 0])
        cur = None
        for off in sorted(self.insts):
            addr24, op, length, m, x = self.insts[off]
            key = addr24 & 0x7FFFFF
            if key in self.labels and 'sub' in self.labels[key]:
                cur = key
            if cur is not None:
                blocks[cur][0] += 1
                blocks[cur][1] += length
        out.append(f'; ROUTINES reached: {len(subs)}')
        out.append('; routine     callers  insts  bytes')
        for a in subs:
            n = len(self.callers.get(a, ()))
            i, b = blocks.get(a, (0, 0))
            out.append(f'sub_{a:06X} {n:7d} {i:6d} {b:6d}')
        # Unreached ranges: bytes that are neither traced code nor anchored
        # data, in runs of at least min_gap bytes.
        covered = bytearray(len(rom))
        for off in self.owner:
            covered[off] = 1
        for s, e, _ in self.data_ranges:
            for off in range(s, min(e, len(rom))):
                covered[off] = 1
        gaps = []
        start = None
        for off in range(len(rom) + 1):
            c = covered[off] if off < len(rom) else 1
            if not c and start is None:
                start = off
            elif c and start is not None:
                if off - start >= min_gap:
                    gaps.append((start, off))
                start = None
        per_bank = defaultdict(int)
        for s, e in gaps:
            per_bank[s // 0x8000] += e - s
        out.append('')
        out.append(f'; UNREACHED ranges (>= {min_gap} bytes): {len(gaps)}, '
                   f'{sum(e - s for s, e in gaps)} bytes')
        out.append('; per bank: ' + ' '.join(
            f'{0x80 | b:02X}={n}' for b, n in sorted(per_bank.items())))
        for s, e in gaps:
            a = file_to_snes(s)
            out.append(f'; unreached {a>>16:02X}:{a&0xFFFF:04X}..'
                       f'{file_to_snes(e-1)&0xFFFF:04X}  o={s:05X}  {e - s} bytes')
        return '\n'.join(out)

# ---------------------------------------------------------------------- main
DATA_ANCHORS = [
    # (file offset start, end, name) — known non-code regions, added as the
    # RE identifies them (cite the reading routine in docs/disasm.md).
]

def parse_entry(s):
    # BB:AAAA[:e] or BB:AAAA:mx=10
    parts = s.split(':')
    addr = (int(parts[0], 16) << 16) | int(parts[1], 16)
    m = x = 0; e = 0
    for p in parts[2:]:
        if p == 'e': e = 1; m = x = 1
        elif p.startswith('mx='): m, x = int(p[3]), int(p[4])
    return addr, m, x, e

def parse_bound(s):
    # BB:AAAA:N -- the jump table at BB:AAAA has exactly N entries
    parts = s.split(':')
    return ((int(parts[0], 16) << 16) | int(parts[1], 16)) & 0x7FFFFF, int(parts[2], 0)

def parse_table(s):
    # BB:AAAA:N[:long][:mx=MX] -- a pointer table of N entries at a SNES
    # address; 2-byte entries take the table's bank, 'long' = 3-byte.
    parts = s.split(':')
    addr = (int(parts[0], 16) << 16) | int(parts[1], 16)
    n = int(parts[2], 0)
    width, m, x = 2, 0, 0
    for p in parts[3:]:
        if p == 'long': width = 3
        elif p.startswith('mx='): m, x = int(p[3]), int(p[4])
    return addr, n, width, m, x

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('rom')
    ap.add_argument('--entry', action='append', default=[])
    ap.add_argument('--entries', action='append', default=[],
                    help='file of --entry/--table lines (repeatable) '
                    '("entry BB:AAAA[:mx=MX]" / "table BB:AAAA:N[:long]"), '
                    '# comments')
    ap.add_argument('--table', action='append', default=[],
                    help='BB:AAAA:N[:long][:mx=MX] seed a pointer table')
    ap.add_argument('--out')
    ap.add_argument('--report', help='write the coverage report here')
    ap.add_argument('--min-gap', type=int, default=32)
    ap.add_argument('--grep')
    ap.add_argument('--no-reset', action='store_true')
    args = ap.parse_args()
    bounds = {}
    for path in args.entries:
        for line in open(path):
            line = line.split('#', 1)[0].split()
            if len(line) != 2:
                continue
            if line[0] == 'bound':
                a, n = parse_bound(line[1])
                bounds[a] = n
                continue
            (args.entry if line[0] == 'entry' else args.table).append(line[1])
    rom = open(args.rom, 'rb').read()
    if len(rom) % 0x8000 == 0x200:
        rom = rom[0x200:]          # strip copier header
    tr = Tracer(rom, DATA_ANCHORS)
    tr.table_bounds = bounds
    if not args.no_reset:
        reset = struct.unpack_from('<H', rom, 0x7FFC)[0]
        tr.add_entry(reset, m=1, x=1, e=1, kind='sub')
        print(f'; RESET = 00:{reset:04X}', file=sys.stderr)
    for s in args.entry:
        a, m, x, e = parse_entry(s)
        tr.add_entry(a, m, x, e, kind='sub')
    for s in args.table:
        a, n, width, m, x = parse_table(s)
        off = snes_to_file(a, len(rom))
        if off is None:
            sys.exit(f'table {s}: not in ROM')
        for i in range(n):
            o = off + width * i
            if width == 2:
                t = (a & 0xFF0000) | struct.unpack_from('<H', rom, o)[0]
            else:
                t = rom[o] | (rom[o+1] << 8) | (rom[o+2] << 16)
            tr.add_entry(t, m, x, 0, kind='sub')
            tr.callers[t & 0x7FFFFF].add(a)
    tr.run()
    if args.report:
        open(args.report, 'w').write(tr.report(args.min_gap) + '\n')
        print(f'wrote {args.report}', file=sys.stderr)
    lst = tr.listing()
    report = []
    report.append(f'; instructions: {len(tr.insts)}  code bytes: {len(tr.owner)}')
    for a, t in sorted(set(tr.unresolved)):
        report.append(f'; UNRESOLVED at {a>>16:02X}:{a&0xFFFF:04X}: {t}')
    for w in sorted(set(tr.warnings)):
        report.append(f'; WARN {w}')
    text = '\n'.join(report) + '\n' + lst + '\n'
    if args.out:
        open(args.out, 'w').write(text)
        print(f'wrote {args.out}: {len(tr.insts)} insts, '
              f'{len(set(tr.unresolved))} unresolved, {len(set(tr.warnings))} warns')
    else:
        sys.stdout.write(text)
    if args.grep:
        rx = re.compile(args.grep)
        for line in lst.splitlines():
            if rx.search(line):
                print(line)

if __name__ == '__main__':
    main()
