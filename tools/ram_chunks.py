#!/usr/bin/env python3
# Umihara Kawase for the Casio Loopy
# Copyright (C) 2026 Derek Quenneville
# SPDX-License-Identifier: GPL-2.0-or-later
"""Which translated chunks to run from RAM, from a console-priced profile.

A chunk in RAM (tools/recomp65816.py RAM_CHUNK_ADDRS, UM_HOT) fetches its
instructions from work RAM instead of the cartridge, which the console
charges more for every fetch; a whole chunk keeps its gotos
(docs/port-design.md). This charges a LoopyMSE --pc-profile (loopymse-prof
--console-cost) of a cartridge build to its um_chunk_NNN functions, by
symbol address and size in the build's ELF, and picks chunks by cycles per
byte until the RAM budget is spent. Each pick is printed with the first
65816 address the chunk holds (src/um_gen/recomp.h of the same generation),
the form RAM_CHUNK_ADDRS takes: chunk numbers change when the code is
regenerated, addresses do not.

Rank from a build with no chunk in RAM (UM_RAM_CHUNKS= in the environment
of the build, tools/recomp65816.py): a chunk already in RAM is charged
RAM's cheaper fetches and ranks too low.

  ram_chunks.py PROFILE ELF --budget BYTES [--gen src/um_gen] [--top N]
"""
import argparse
import os
import re
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
from pc_profile import wsl_path  # noqa: E402

NM = "/home/techk/wonderful/toolchain/gcc-sh-elf/bin/sh-elf-nm"


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("profile")
    ap.add_argument("elf")
    ap.add_argument("--budget", type=int, required=True, help="bytes of RAM for chunks")
    ap.add_argument("--gen", default=os.path.join(HERE, "..", "src", "um_gen"))
    ap.add_argument("--top", type=int, default=20)
    args = ap.parse_args()

    r = subprocess.run(["wsl", NM, "-S", wsl_path(args.elf)], capture_output=True, text=True,
                       env=dict(os.environ, MSYS_NO_PATHCONV="1"))
    chunks = []
    for line in r.stdout.splitlines():
        p = line.split()
        if len(p) == 4 and re.fullmatch(r"_um_chunk_\d+", p[3]):
            chunks.append((int(p[0], 16), int(p[1], 16), int(p[3][10:])))
    chunks.sort()
    cycles = {c: 0 for _, _, c in chunks}
    starts = [a for a, _, _ in chunks]
    import bisect
    for line in open(args.profile):
        if line.startswith("#"):
            continue
        a, n = line.split()
        a = int(a, 16)
        k = bisect.bisect_right(starts, a) - 1
        if k >= 0 and a < chunks[k][0] + chunks[k][1]:
            cycles[chunks[k][2]] += int(n)
    first = {}
    hdr = open(os.path.join(args.gen, "recomp.h"), encoding="utf-8").read()
    for m in re.finditer(r"\{ 0x([0-9A-F]{6}), 0x([0-9A-F]{6}), um_chunk_(\d+) \}", hdr):
        first[int(m.group(3))] = int(m.group(1), 16)

    ranked = sorted(((cycles[c] / size, c, size) for _, size, c in chunks if size), reverse=True)
    total = sum(cycles.values())
    left = args.budget
    picks = []
    print("chunk   bytes      cycles  share  cycles/byte  first address")
    for i, (cpb, c, size) in enumerate(ranked):
        take = size <= left
        if take:
            left -= size
            picks.append(c)
        if i < args.top:
            a = first.get(c, 0)
            print(f"  {c:03d} {size:7d} {cycles[c]:12,d} {100 * cycles[c] / max(total, 1):5.1f}% "
                  f"{cpb:10.0f}  {a | 0x800000 if a < 0x400000 else a:06X}{'  *' if take else ''}")
    got = sum(cycles[c] for c in picks)
    print(f"picked {len(picks)} chunks, {args.budget - left} bytes, {100 * got / max(total, 1):.1f}% "
          f"of the chunks' cycles")
    print("RAM_CHUNK_ADDRS = {" + ", ".join(
        f"0x{(first[c] | 0x800000) if first[c] < 0x400000 else first[c]:06X}" for c in sorted(picks)) + "}")


if __name__ == "__main__":
    main()
