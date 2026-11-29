#!/usr/bin/env python3
# Umihara Kawase for the Casio Loopy
# Copyright (C) 2026 Derek Quenneville
# SPDX-License-Identifier: GPL-2.0-or-later
"""Hot translated blocks from a LoopyMSE CPU profile, for the generator.

Charges the profile's cycles (tools/pc_profile.py) to 65816 blocks: each
SH-1 address of a translated chunk goes to the 65816 instruction whose
`// BBAAAA` comment precedes its source line, and that to the block (from
the block table in src/um_gen/recomp.h) it belongs to. Writes the blocks
by cycles, which tools/recomp65816.py uses to place the hottest code in
chunks that run from RAM (a fetch there costs a third of a cartridge ROM
fetch).

The file holds 65816 addresses and cycle counts only, like
tools/um_widths.txt; blocks are identified by address, so a list stays
valid across regenerations while the traced code is the same.

  hot_blocks.py PROFILE ELF [-o tools/um_hot_blocks.txt] [--gen src/um_gen]
"""
import argparse
import bisect
import collections
import os
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import pc_profile  # noqa: E402

COMMENT = re.compile(r"^\s*// ([0-9A-F]{6}) ")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("profile")
    ap.add_argument("elf")
    ap.add_argument("-o", "--out", default=os.path.join(HERE, "um_hot_blocks.txt"))
    ap.add_argument("--gen", default=os.path.join(HERE, "..", "src", "um_gen"))
    ap.add_argument("--what", default="", help="what the profile ran, for the file's header "
                    "(e.g. ' of the whole game, movie 2823M, console-priced')")
    args = ap.parse_args()

    counts = {}
    header = ""
    for line in open(args.profile):
        if line.startswith("#"):
            if line.startswith("# watch") or not header:
                header = line.strip()
            continue
        a, n = line.split()
        counts[int(a, 16)] = int(n)
    where = pc_profile.resolve(args.elf, sorted(counts))

    comments = {}
    inst = collections.Counter()
    for a, n in counts.items():
        fn, f, ln = where[a]
        if not f.startswith("recomp_"):
            continue
        if f not in comments:
            lines, addrs = [], []
            for i, l in enumerate(open(os.path.join(args.gen, f), encoding="utf-8"), 1):
                m = COMMENT.match(l)
                if m:
                    lines.append(i)
                    addrs.append(int(m.group(1), 16) & 0x7FFFFF)
            comments[f] = (lines, addrs)
        lines, addrs = comments[f]
        k = bisect.bisect_right(lines, ln) - 1
        if k >= 0:
            inst[addrs[k]] += n

    hdr = open(os.path.join(args.gen, "recomp.h"), encoding="utf-8").read()
    leaders = sorted(int(m.group(1), 16) for m in re.finditer(r"\{ 0x([0-9A-F]{6}), \d+, \d+ \}", hdr))
    blocks = collections.Counter()
    for a, n in inst.items():
        k = bisect.bisect_right(leaders, a) - 1
        blocks[leaders[k] if k >= 0 else a] += n

    with open(args.out, "w", newline="\n") as f:
        f.write("# Hot translated blocks: 65816 block address, CPU cycles in the profile window.\n")
        f.write(f"# tools/hot_blocks.py from a LoopyMSE --pc-profile{args.what};\n")
        f.write(f"# profile {os.path.basename(args.profile)}: {header.lstrip('# ')}\n")
        for b, n in blocks.most_common():
            f.write(f"{b:06X} {n}\n")
    print(f"wrote {args.out}: {len(blocks)} blocks, {sum(blocks.values()):,} cycles")


if __name__ == "__main__":
    main()
