# Umihara Kawase for the Casio Loopy
# Copyright (C) 2026 Derek Quenneville
# SPDX-License-Identifier: GPL-2.0-or-later
"""Check of docs/physics.md §5 "Objects" / "Verification" ($0602 = Σ node
lengths): lists the frames of mesen/phys_trace.lua's output where $0602 !=
the sum of node[i].+$A for i = 1..n (no ROM data used).

  python tools/physcheck/line_length_sum.py <ref>/phys
"""
import os
import re
import sys

if len(sys.argv) != 2:
    sys.exit(__doc__)
REF = sys.argv[1]

hdr = None
rows = {}
for line in open(os.path.join(REF, "phys_trace.txt")):
    if line.startswith("# frame"):
        hdr = line[2:].split()
        continue
    if line.startswith("#"):
        continue
    p = line.split()
    rows[int(p[0])] = dict(zip(hdr, p))

bad = 0
tot = 0
for line in open(os.path.join(REF, "nodes.txt")):
    if line.startswith("#"):
        continue
    f, d, n = (int(v) for v in line.split()[:3])
    nodes = re.findall(r"\[([^\]]*)\]", line)
    lens = [int(v.split()[5], 16) for v in nodes]
    s = sum(lens[1:n + 1]) & 0xFFFF
    r = rows[f]
    tot += 1
    if s != int(r["0602"], 16):
        bad += 1
        print("frame", f, "d", d, "n", n, "sum", hex(s), "0602", r["0602"],
              "0604", r["0604"], "0608", r["0608"], "0620", r["0620"])
        print("   ", line.strip()[:400])
        for g in (f - 1, f + 1):
            if g in rows:
                q = rows[g]
                print("    frame", g, "0602", q["0602"], "0604", q["0604"],
                      "0608", q["0608"], "0600", q["0600"])
print(f"{tot - bad} of {tot} frames agree")
