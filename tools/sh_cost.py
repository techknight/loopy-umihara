#!/usr/bin/env python3
# Umihara Kawase for the Casio Loopy
# Copyright (C) 2026 Derek Quenneville
# SPDX-License-Identifier: GPL-2.0-or-later
"""Static SH-1 cost of each translated 65816 instruction, weighted by how
often the original runs it.

Reads `sh-elf-objdump -dl` listings of the chunk objects (one per
src/um_gen/recomp_NNN.c), charges every SH instruction to the 65816
instruction whose `// BBAAAA` comment most recently precedes its source
line, and joins that with ref/exec_hist.txt (mesen/exec_hist.lua). Prints
SH instructions per 65816 instruction by mnemonic+mode, and the estimated
SH instructions executed per frame for each. Speed work input only: it
decides what code generation to change, never game behaviour.

Branch-free estimate: every SH instruction charged to an instruction is
counted once per execution, including slow paths not taken, so it
overstates instructions with large cold paths.

  sh_cost.py DL_DIR [--gen src/um_gen] [--hist ../ref/exec_hist.txt] [--top 30]
"""
import argparse
import bisect
import collections
import glob
import os
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import dis65816 as D  # noqa: E402
import sfc  # noqa: E402

COMMENT = re.compile(r"^\s*// ([0-9A-F]{6}) ")
LINEREF = re.compile(r"recomp_(\d{3})\.c:(\d+)")
INSN = re.compile(r"^\s+[0-9a-f]+:\s+[0-9a-f]{2} [0-9a-f]{2}\s+\S")


def lorom_offset(a):
    return (((a >> 16) & 0x3F) << 15) | (a & 0x7FFF)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("dl_dir")
    ap.add_argument("--gen", default=os.path.join(HERE, "..", "src", "um_gen"))
    ap.add_argument("--hist", default=os.path.join(HERE, "..", "..", "ref", "exec_hist.txt"))
    ap.add_argument("--frames", type=int, default=800)
    ap.add_argument("--top", type=int, default=30)
    args = ap.parse_args()

    rom = open(sfc.require().path, "rb").read()
    if len(rom) % 0x8000 == 0x200:
        rom = rom[0x200:]

    sh = collections.Counter()   # 65816 address (normalised) -> SH instructions
    for dl in sorted(glob.glob(os.path.join(args.dl_dir, "recomp_*.dl"))):
        num = os.path.basename(dl)[7:10]
        src = open(os.path.join(args.gen, f"recomp_{num}.c"), encoding="utf-8").read().split("\n")
        lines, addrs = [], []
        for i, l in enumerate(src, 1):
            m = COMMENT.match(l)
            if m:
                lines.append(i)
                addrs.append(int(m.group(1), 16) & 0x7FFFFF)
        cur = None
        for l in open(dl, encoding="utf-8", errors="replace"):
            m = LINEREF.search(l)
            if m and m.group(1) == num:
                k = bisect.bisect_right(lines, int(m.group(2))) - 1
                cur = addrs[k] if k >= 0 else None
                continue
            if INSN.match(l) and cur is not None and ".word" not in l and ".long" not in l:
                sh[cur] += 1

    counts = {}
    for l in open(args.hist, encoding="utf-8"):
        if l.startswith("#"):
            continue
        a, n = l.split()
        counts[int(a, 16)] = int(n)

    per_kind_static = collections.defaultdict(list)
    per_kind_weight = collections.Counter()
    per_kind_exec = collections.Counter()
    total = 0
    for a, n in sh.items():
        mn, mode = D.OPS[rom[lorom_offset(a)]]
        kind = f"{mn} {mode}"
        per_kind_static[kind].append(n)
        c = counts.get(a, 0)
        per_kind_weight[kind] += n * c
        per_kind_exec[kind] += c
        total += n * c
    print(f"estimated SH instructions per frame: {total / args.frames:,.0f} "
          f"(branch-free count, {args.frames} frames)")
    print(f"\n{'kind':<12} {'SH/inst':>7} {'exec/frame':>10} {'SH/frame':>9} {'share':>6}")
    cum = 0
    for kind, w in per_kind_weight.most_common(args.top):
        cum += w
        ex = per_kind_exec[kind]
        avg = w / ex if ex else 0
        print(f"{kind:<12} {avg:7.1f} {ex / args.frames:10.1f} {w / args.frames:9.0f} "
              f"{100 * w / total:5.1f}%  cum {100 * cum / total:5.1f}%")


if __name__ == "__main__":
    main()
