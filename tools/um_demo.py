#!/usr/bin/env python3
# Umihara Kawase for the Casio Loopy
# Copyright (C) 2026 Derek Quenneville
# SPDX-License-Identifier: GPL-2.0-or-later
"""Decode the attract demos' input streams from the ROM.

Format and table: docs/disasm.md "Pad input" and "Attract demo selection".
The table at 82:AA8E has three 4-byte entries: pointer word, bank byte,
field byte. Playback (80:8AEB) starts with the count at 1, so the first
frame advances the pointer by 2 before reading: records start at
pointer+2. Each record is (buttons, frames); the word $00FF ends the demo.

  um_demo.py                 summary of the three demos
  um_demo.py --frames N      per-frame pad words for demo N (0-2)
  um_demo.py --hash          SHA-1 per demo of the per-frame pad stream
                             (test/golden/demo_sha1.txt)
"""
import argparse
import hashlib
import struct
import sys

import sfc

TABLE = 0x82AA8E
ENTRIES = 3


def pad_word(b):
    # 80:8B0F-8B1F
    return ((b & 0x8F) << 8) | ((b << 1) & 0xA0)


def demos(rom):
    out = []
    for i in range(ENTRIES):
        e = rom.read_lorom(TABLE + 4 * i, 4)
        ptr, bank, field = struct.unpack_from("<H", e)[0], e[2], e[3]
        records = []
        p = ptr
        ended = "terminator"
        while True:
            if p + 2 > 0xFFFE:
                # 80:8AFA advances within the 16-bit pointer only; the next
                # record would straddle or leave the bank's ROM. The
                # built-in demos run into this, and the play loop ends the
                # demo before the last record runs out.
                ended = "bank end"
                break
            p += 2
            addr = (bank << 16) | p
            w = struct.unpack("<H", rom.read_lorom(addr, 2))[0]
            if w == 0x00FF:
                break
            records.append((w & 0xFF, w >> 8, addr))
        out.append({"index": i, "ptr": ptr, "bank": bank, "field": field,
                    "records": records, "ended": ended})
    return out


def frames(demo):
    # Record k lasts its count in frames. The count $0265-$0266 is 16-bit
    # (80:8B0C stores the count byte with the high byte 0, 80:8AF5 DEC with
    # M = 0), so a count byte of 0 would last 65536 frames, reproduced as
    # such. No built-in demo plays such a record: each ends at its exit
    # first (docs/disasm.md "Built-in demos").
    seq = []
    for b, n, _ in demo["records"]:
        seq.extend([pad_word(b)] * (n if n else 65536))
    return seq


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--frames", type=int)
    ap.add_argument("--hash", action="store_true")
    args = ap.parse_args()
    rom = sfc.require()
    ds = demos(rom)
    if args.frames is not None:
        for f, w in enumerate(frames(ds[args.frames])):
            print(f"{f} {w:04X}")
        return
    for d in ds:
        fr = frames(d)
        if args.hash:
            h = hashlib.sha1(b"".join(struct.pack("<H", w) for w in fr)).hexdigest()
            print(f"{h}  demo{d['index']}.field{d['field']:02X}.pad")
            continue
        zero = sum(1 for b, n, _ in d["records"] if n == 0)
        used = 0
        for b, _, _ in d["records"]:
            used |= b
        print(f"demo {d['index']}: field ${d['field']:02X}, "
              f"table {d['bank']:02X}:{d['ptr']:04X}, "
              f"{len(d['records'])} records, {len(fr)} frames, "
              f"count-0 records {zero}, button bits used ${used:02X}, "
              f"last record at {d['records'][-1][2]:06X} ({d['ended']})")


if __name__ == "__main__":
    main()
