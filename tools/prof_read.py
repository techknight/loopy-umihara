#!/usr/bin/env python3
"""Read the sampling profile a PROFILE=1 cartridge build leaves in its save
RAM (platform/lp_main.c) and name the hot code.

Layout at the start of save RAM (big-endian longwords):
  0  magic 'UMPF'
  4  total samples
  8  samples inside I/O handling
  12 samples in the interpreter
  16 samples in the run loop / platform code
  20 number of buckets N
  24 N longwords: samples per chunk (bucket k = chunk k)

Chunk ranges come from src/um_gen/recomp.h.

  prof_read.py SAVFILE [--top N]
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
    ap.add_argument("--recomp-h", default=os.path.join(HERE, "..", "src", "um_gen", "recomp.h"))
    args = ap.parse_args()
    data = open(args.sav, "rb").read()
    if data[:4] != b"UMPF":
        raise SystemExit(f"{args.sav}: no profile (magic {data[:4]!r})")
    total, io, interp, loop, n = struct.unpack_from(">5I", data, 4)
    counts = struct.unpack_from(f">{n}I", data, 24)
    ranges = []
    for line in open(args.recomp_h):
        m = re.search(r"\{ 0x([0-9A-F]{6}), 0x([0-9A-F]{6}), um_chunk_(\d+) \}", line)
        if m:
            ranges.append((int(m.group(1), 16), int(m.group(2), 16)))
    print(f"samples {total} (2 ms each): I/O {io} ({100 * io / max(total, 1):.1f}%), "
          f"interpreter {interp}, run loop/platform {loop} ({100 * loop / max(total, 1):.1f}%)")
    order = sorted(range(len(counts)), key=lambda k: -counts[k])
    for k in order[:args.top]:
        if counts[k] == 0:
            break
        rng = ranges[k] if k < len(ranges) else (0, 0)
        print(f"  chunk {k:3d}  {counts[k]:6d}  {100 * counts[k] / max(total, 1):5.1f}%  "
              f"{0x800000 | rng[0]:06X}-{0x800000 | rng[1]:06X}")


if __name__ == "__main__":
    main()
