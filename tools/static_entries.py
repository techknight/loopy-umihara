#!/usr/bin/env python3
# Umihara Kawase for the Casio Loopy
# Copyright (C) 2026 Derek Quenneville
# SPDX-License-Identifier: GPL-2.0-or-later
"""Entry points for every handler the game's type tables can reach, from
the ROM, so the translation covers the code of every actor and object type
and not only those some recorded run happened to execute.

Two tables give each field's actor and object types their code:

  actor definitions   81:D3E9, a word per type (81:ED32: LDA $81D3E9,X with
                      X = 2 * type, for each of the field record's actor
                      types, 81:ECF7-ED07; the definition pointer is kept at
                      $0490 + 2 * slot and copied to the actor's +$1A). 64
                      types: the table ends at 81:D469, where code begins,
                      and the first definition starts at 81:D47C.
  object structures   82:A75B, a word per type (81:ED4A: LDA $82A75B,X, for
                      the record's object types, 81:ED16-ED26; kept at
                      $0670 + 2 * slot). 64 types: the table ends at 82:A7DB
                      (an RTS, the shared do-nothing handler), and the first
                      structure starts at 82:A7DC.

A record's length is the distance to the next distinct record (definitions
are 30 bytes, structures 15; a few definitions are 12 or 22 and overlap the
next one's data). Only the handler words inside a record count:

  actor definition    +$00 JSR ($0000,X) 81:9AEC, JMP ($0000,X) 81:9C6C,
                           81:B3D6
                      +$02 JSR ($0002,X) 81:CC7E, 81:CDFE
                      +$04 JSR ($0004,X) 81:9C8B, 81:9E58, 81:9FF8, 81:A090
                      +$06 JMP ($0006,X) 81:9C59
                      +$16 JSR ($0016,X) 81:CC92
                      +$1A JMP ($001A,X) 81:9DA7
                      +$1C JMP ($001C,X) 81:9B9B
                      (X = the actor's +$1A, or $0490,X at 81:CDFA)
  object structure    +$00 JSR ($0000,X) 82:80DD
                      +$02 JSR ($0002,X) 82:8080
                      +$04 JSR ($0004,X) 82:80AE
                      +$06 JSR ($0006,X) 82:8595 (JSL 82:8593 from
                           80:B06C, X = $0670,X)
                      +$08 JSR ($0008,X) 82:8147
                      (X = $0670,Y)

Bank-$80 routines called from other banks go through a trampoline,
80:8A04: REP #$30; PHA; PHY; PHA; LDA #$8A0F; STA $05,S; PLA; RTS. The
RTS pops the caller's Y, so the trampoline jumps to Y + 1 in bank $80 with
mx=00, and the routine's own RTS lands on 80:8A10, an RTL back to the
caller. Every caller loads Y with an immediate just before the JSL, so the
scan below finds each target from the bytes LDY #imm; JSL $808A04 (and
checks that every JSL to a trampoline was found that way). The tracer sees
a target only as the middle of a straight run (80:B3D6 after 80:B3D3), so
without an entry it is not a block start and runs in the interpreter.
Trampolines are found by their bytes, not by address: PHA; PHY; PHA;
LDA #ret; STA $05,S; PLA; RTS, anywhere in the ROM.

The other indirect transfers -- pointers kept in WRAM, pushed return
addresses, jump tables the tracer over-reads -- are read one by one and
listed with their evidence in tools/um_entries_ptrs.txt.

Every one of those call sites runs with 16-bit A and index (mx=00 in the
listing), and JSR/JMP keep P, so every handler is entered with mx=00. A
word below $8000 is not a handler (the zeros of the short records).

  static_entries.py [ROM] [--out tools/um_entries_static.txt]

The output is generated: rerun this after changing the rules above, not
the file.
"""
import argparse
import os
import struct
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import sfc  # noqa: E402

TABLES = [
    # name, table, types, first record, handler offsets, longest record
    ("actor definition", 0x81D3E9, 64, 0x81D47C, (0x00, 0x02, 0x04, 0x06, 0x16, 0x1A, 0x1C), 0x1E),
    ("object structure", 0x82A75B, 64, 0x82A7DC, (0x00, 0x02, 0x04, 0x06, 0x08), 0x0F),
]


def offset(a):
    return (((a >> 16) & 0x7F) << 15) | (a & 0x7FFF)


def word(rom, a):
    return struct.unpack_from("<H", rom, offset(a))[0]


def snes(off):
    """The bank $80-$FF (FastROM) address of a file offset."""
    return 0x800000 | ((off >> 15) << 16) | 0x8000 | (off & 0x7FFF)


TRAMPOLINE = bytes.fromhex("485A48A9")     # PHA PHY PHA LDA #ret ...
TRAMPOLINE_TAIL = bytes.fromhex("83056860")   # ... STA $05,S PLA RTS


def trampolines(rom):
    """Each trampoline's address (the REP #$30 before it included when there)."""
    found = []
    at = rom.find(TRAMPOLINE)
    while at >= 0:
        if rom[at + 6:at + 10] == TRAMPOLINE_TAIL:
            start = at - 2 if rom[at - 2:at] == b"\xC2\x30" else at
            found.append(snes(start))
        at = rom.find(TRAMPOLINE, at + 1)
    return found


def trampoline_targets(rom, out):
    for t in trampolines(rom):
        jsl = b"\x22" + struct.pack("<H", t & 0xFFFF) + bytes([t >> 16])
        calls = loaded = 0
        at = rom.find(jsl)
        while at >= 0:
            calls += 1
            if at >= 3 and rom[at - 3] == 0xA0:       # LDY #imm (16-bit)
                y = struct.unpack_from("<H", rom, at - 2)[0]
                target = (t & 0xFF0000) | ((y + 1) & 0xFFFF)
                why = f"trampoline {t >> 16:02X}:{t & 0xFFFF:04X} called with Y = ${y:04X} at {snes(at) >> 16:02X}:{snes(at) & 0xFFFF:04X}"
                out.setdefault(target, []).append(why)
                loaded += 1
            at = rom.find(jsl, at + 1)
        if loaded != calls:
            sys.exit(f"trampoline {t:06X}: {calls - loaded} of {calls} calls do not load Y just before")
        print(f"trampoline {t >> 16:02X}:{t & 0xFFFF:04X}: {calls} calls")


def entries(rom):
    out = {}
    trampoline_targets(rom, out)
    for name, table, types, first, offs, longest in TABLES:
        bank = table & 0xFF0000
        recs = {}
        for t in range(types):
            recs.setdefault(word(rom, table + 2 * t), []).append(t)
        starts = sorted(r for r in recs if r >= (first & 0xFFFF))
        for i, r in enumerate(starts):
            length = min(longest, (starts[i + 1] - r) if i + 1 < len(starts) else longest)
            for o in offs:
                if o + 2 > length:
                    continue
                h = word(rom, bank | (r + o))
                if h < 0x8000:
                    continue
                why = f"{name} {bank >> 16:02X}:{r:04X} +${o:02X} (types {','.join(map(str, recs[r]))})"
                out.setdefault(bank | h, []).append(why)
    return out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("rom", nargs="?")
    ap.add_argument("--out", default=os.path.join(HERE, "um_entries_static.txt"))
    args = ap.parse_args()
    rom = open(args.rom, "rb").read() if args.rom else sfc.require().data
    if len(rom) % 0x8000 == 512:
        rom = rom[512:]
    found = entries(rom)
    with open(args.out, "w", newline="\n") as f:
        f.write("# Generated by tools/static_entries.py from the ROM: the handlers of every\n"
                "# actor definition (81:D3E9) and object structure (82:A75B), and the\n"
                "# targets of the cross-bank trampoline (80:8A04), all entered with mx=00\n"
                "# (the call sites' widths). Do not edit; rerun the tool.\n")
        for a in sorted(found):
            whys = found[a]
            more = f" (+{len(whys) - 1} more)" if len(whys) > 1 else ""
            f.write(f"entry {a >> 16:02X}:{a & 0xFFFF:04X}:mx=00  # {whys[0]}{more}\n")
    print(f"wrote {args.out}: {len(found)} entries")


if __name__ == "__main__":
    main()
