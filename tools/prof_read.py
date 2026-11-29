#!/usr/bin/env python3
# Umihara Kawase for the Casio Loopy
# Copyright (C) 2026 Derek Quenneville
# SPDX-License-Identifier: GPL-2.0-or-later
"""Read the sampling profile a PROFILE=1 cartridge build leaves in its save
RAM (platform/lp_main.c) and name the hot code.

Layout 'UMP2' at the start of save RAM (big-endian longwords):
  0  magic 'UMP2'
  4  total samples
  8  samples inside I/O handling (overlaps the others)
  12 samples in the interpreter
  16 samples in the run loop between chunks
  20 samples in the platform's present (including its wait for vsync)
  24 samples elsewhere (platform drawing, clock, ...)
  28 number of buckets N
  32 N longwords: samples per chunk (bucket k = chunk k)
(The older 'UMPF' layout has no present/other fields.)

Chunk ranges come from src/um_gen/recomp.h.

  prof_read.py SAVFILE [--top N] [--frames F]
"""
import argparse
import os
import re
import struct

HERE = os.path.dirname(os.path.abspath(__file__))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("sav")
    ap.add_argument("--top", type=int, default=25)
    ap.add_argument("--frames", type=int, default=230, help="game frames profiled (for ms per frame)")
    ap.add_argument("--recomp-h", default=os.path.join(HERE, "..", "src", "um_gen", "recomp.h"))
    args = ap.parse_args()
    data = open(args.sav, "rb").read()
    magic = data[:4]
    if magic == b"UMP2":
        total, io, interp, loop, present, other, n = struct.unpack_from(">7I", data, 4)
        base = 32
    elif magic == b"UMPF":
        total, io, interp, loop, n = struct.unpack_from(">5I", data, 4)
        present = other = 0
        base = 24
    else:
        raise SystemExit(f"{args.sav}: no profile (magic {magic!r})")
    counts = struct.unpack_from(f">{n}I", data, base)
    ranges = []
    for line in open(args.recomp_h):
        m = re.search(r"\{ 0x([0-9A-F]{6}), 0x([0-9A-F]{6}), um_chunk_(\d+) \}", line)
        if m:
            ranges.append((int(m.group(1), 16), int(m.group(2), 16)))

    def ms(k):
        return 2.0 * k / max(args.frames, 1)

    chunks = sum(counts)
    print(f"samples {total} (2 ms each) over {args.frames} frames = {ms(total):.1f} ms/frame")
    print(f"  chunks     {chunks:6d} {ms(chunks):6.1f} ms/frame")
    print(f"  run loop   {loop:6d} {ms(loop):6.1f} ms/frame")
    print(f"  present    {present:6d} {ms(present):6.1f} ms/frame")
    print(f"  other      {other:6d} {ms(other):6.1f} ms/frame")
    print(f"  interp     {interp:6d} {ms(interp):6.1f} ms/frame")
    print(f"  (I/O, inside the above: {io} {ms(io):.1f} ms/frame)")
    tb = base + 4 * n
    if data[tb:tb + 4] == b"UMV1":
        fr, csum, cmax, vsum, vmax, psum, pmax = struct.unpack_from(">7I", data, tb + 4)
        d = max(fr, 1)
        print(f"  timed frames {fr} (LP_ClockMS): core {csum / d:.1f} ms mean / {cmax} max, "
              f"video {vsum / d:.1f} / {vmax}, present {psum / d:.1f} / {pmax}")
        if data[tb + 32:tb + 36] == b"VPRT":
            parts = struct.unpack_from(">16I", data, tb + 36)
            names = ["blank/palette", "hdma lines", "bitmap dirty (other)", "bg1", "bg2 rest", "bg3 rest",
                     "obj walk", "bitmap cell redraw", "obj dirty recopy", "oam staging", "bitmap map compare",
                     "bitmap tile compare"]
            print("  video by part (ms/frame): " + ", ".join(f"{nm} {ms(c):.1f}" for nm, c in zip(names, parts)))
    order = sorted(range(len(counts)), key=lambda k: -counts[k])
    for k in order[:args.top]:
        if counts[k] == 0:
            break
        rng = ranges[k] if k < len(ranges) else (0, 0)
        print(f"  chunk {k:3d}  {counts[k]:6d}  {ms(counts[k]):5.2f} ms  "
              f"{0x800000 | rng[0]:06X}-{0x800000 | rng[1]:06X}")


if __name__ == "__main__":
    main()
