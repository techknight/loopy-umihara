#!/usr/bin/env python3
# Umihara Kawase for the Casio Loopy
# Copyright (C) 2026 Derek Quenneville
# SPDX-License-Identifier: GPL-2.0-or-later
"""Rebuild the SPC700 RAM image Puzzle Bobble uploads (Phase 4 of the
finishing plan; docs/audio.md).

The 65816 side: sub_058B10 is the stock IPL protocol -- wait for $BBAA,
send $CC, then chunks of [u16 size][u16 dest] followed by `size` bytes;
a zero size is the final chunk and its dest is where the SPC700 jumps.
Three blocks go up at reset (85:810C..8132): block A at $8B:86EB (the
driver and its tables), block B at $8C:8BBB (samples), block C at
$8B:E643 (samples and the instrument table, then the jump into the
driver). Every round start (sub_05FEB8, from 80:B951) shuts the driver
down and re-sends block C -- or the alternate block C at $8C:F06B when
the round's bit is set in the bitmaps at 85:FF30/FF38.

Usage:
  python tools/spc_image.py ROM [--alt] [--image out.bin] [--map]
                                [--rounds]

--image writes the 64 KB image; --map prints every chunk; --rounds
lists which of the 100 rounds take the alternate block C. --alt builds
the image with the alternate block C in place of the default one.

Nothing here reads the SPC700 code; that is tools/dis_spc700.py.
"""
import argparse
import re
import sys

# LDA #addr / STA $C0 / LDA #bank / STA $C2 / JSL sub_058B10: the
# upload triplets in the reset path (85:810C..8132).
UPLOAD = re.compile(
    rb"\xA9(..)\x85\xC0\xA9(..)\x85\xC2\x22(...)", re.S)
# sub_05FEB8's two block-C pointers, default then alternate (85:FF0C..
# FF20), and the bitmap lookups before them (85:FF01/FF04).
ALT = re.compile(
    rb"\xB9(..)\x3D(..)\x29\xFF\x00\xD0.\xA9(..)\x85\xC0\xA9(..)\x85\xC2"
    rb"\x80.\xA9(..)\x85\xC0\xA9(..)\x85\xC2\x22(...)", re.S)


def lo(bank, addr):
    return (bank & 0x7F) * 0x8000 + (addr - 0x8000)


class Chunk:
    def __init__(self, src, dest, size, data):
        self.src, self.dest, self.size, self.data = src, dest, size, data


def walk(d, off):
    """The chunks of one block, and the address its last one jumps to."""
    chunks = []
    while True:
        size = d[off] | (d[off + 1] << 8)
        dest = d[off + 2] | (d[off + 3] << 8)
        off += 4
        if size == 0:
            return chunks, dest
        if dest + size > 0x10000:
            sys.exit(f"spc_image: chunk at {off - 4:#x} overruns SPC RAM")
        chunks.append(Chunk(off - 4, dest, size, d[off:off + size]))
        off += size


def blocks(d):
    """The three reset-time block offsets, the alternate block C, and the
    round bitmaps, all off the code."""
    ups = []
    for m in UPLOAD.finditer(d):
        addr = m.group(1)[0] | (m.group(1)[1] << 8)
        bank = m.group(2)[0]
        target = m.group(3)
        ups.append((m.start(), lo(bank, addr), target))
    # The reset path's three share one JSL target and sit within a few
    # dozen bytes of each other.
    runs = []
    for i in range(len(ups) - 2):
        a, b, c = ups[i:i + 3]
        if a[2] == b[2] == c[2] and c[0] - a[0] < 64:
            runs.append((a[1], b[1], c[1], a[2]))
    if len(runs) != 1:
        sys.exit(f"spc_image: reset uploads: {len(runs)} candidate runs")
    src_a, src_b, src_c, jsl = runs[0]

    ms = list(ALT.finditer(d))
    if len(ms) != 1 or ms[0].group(7) != jsl:
        sys.exit("spc_image: sub_05FEB8's block-C pointers not found")
    m = ms[0]
    bank_lo = lo(0x85, m.group(2)[0] | (m.group(2)[1] << 8))   # $FF30, X
    bank_hi = lo(0x85, m.group(1)[0] | (m.group(1)[1] << 8))   # $FF38, Y
    def_c = lo(m.group(4)[0], m.group(3)[0] | (m.group(3)[1] << 8))
    alt_c = lo(m.group(6)[0], m.group(5)[0] | (m.group(5)[1] << 8))
    if def_c != src_c:
        sys.exit("spc_image: the round's default block C is not the reset's")
    return dict(a=src_a, b=src_b, c=src_c, alt_c=alt_c,
                bits=bank_lo, bytes=bank_hi)


def alt_rounds(d, b):
    """sub_05FEB8 (85:FEF3..FF0A): round r takes the alternate block C
    when byte (r-1) >> 3 of the $FF38 table ANDed with byte (r-1) & 7 of
    the $FF30 table is nonzero."""
    out = []
    for r in range(1, 101):
        i = r - 1
        if d[b["bytes"] + (i >> 3)] & d[b["bits"] + (i & 7)]:
            out.append(r)
    return out


def build(d, b, alt=False):
    image = bytearray(0x10000)
    cmap = []
    entry = None
    for name, off in (("A", b["a"]), ("B", b["b"]),
                      ("C", b["alt_c"] if alt else b["c"])):
        chunks, jump = walk(d, off)
        for c in chunks:
            image[c.dest:c.dest + c.size] = c.data
            cmap.append((name, c))
        cmap.append((name, Chunk(0, jump, 0, b"")))
        entry = jump
    return bytes(image), cmap, entry


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("rom")
    ap.add_argument("--alt", action="store_true")
    ap.add_argument("--image")
    ap.add_argument("--map", action="store_true")
    ap.add_argument("--rounds", action="store_true")
    args = ap.parse_args()
    d = open(args.rom, "rb").read()
    if len(d) % 0x8000 == 0x200:
        d = d[0x200:]
    b = blocks(d)
    print(f"blocks: A {b['a']:#x} B {b['b']:#x} C {b['c']:#x} "
          f"alt C {b['alt_c']:#x}; bitmaps {b['bits']:#x}/{b['bytes']:#x}")
    image, cmap, entry = build(d, b, args.alt)
    if args.map:
        for name, c in cmap:
            if c.size:
                print(f"  {name} rom {c.src:#07x} -> spc ${c.dest:04X}.."
                      f"${c.dest + c.size - 1:04X} ({c.size} bytes)")
            else:
                print(f"  {name} jump ${c.dest:04X}")
    print(f"entry after the last block: ${entry:04X}")
    if args.rounds:
        print("alternate block C rounds:", alt_rounds(d, b))
    if args.image:
        open(args.image, "wb").write(image)
        print(f"wrote {args.image}")


if __name__ == "__main__":
    main()
