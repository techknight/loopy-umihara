#!/usr/bin/env python3
# Umihara Kawase for the Casio Loopy
# Copyright (C) 2026 Derek Quenneville
# SPDX-License-Identifier: GPL-2.0-or-later
"""Check of docs/physics.md §5 "Census coverage and checks" (lure orientation
against ref/phys from mesen/phys_trace.lua) and of the "Verification" row
"Lure orientation". Tables 80:DC35 and 80:8E05 are read from the ROM at run
time.

  python tools/physcheck/lure_orientation_check.py <ref>/phys


1. node1 - node0 == 80:DC35[$0508 & $FC] on every logged frame.
2. Flying/hooked frames (80:DB23 path): predicted new angle
   a - 4*min(s,3) / a + 4*min(s,3) toward t = ((80:8D00(node2-node0)+8)>>2)&$FC,
   assuming the 80:D2FF probe never blocks. Mismatches are listed (blocking,
   inserts and the per-segment loop can explain them; this only checks the
   direction and step rule on free frames).
"""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from romutil import rom  # noqa: E402

if len(sys.argv) != 2:
    sys.exit(__doc__)
REF = sys.argv[1]


def off(a):
    return ((a >> 16) & 0x7F) * 0x8000 + ((a & 0xFFFF) - 0x8000)


def s16(v):
    v &= 0xFFFF
    return v - 0x10000 if v & 0x8000 else v


R = rom()
DC35 = []
for k in range(64):
    o = off(0x80DC35) + 4 * k
    DC35.append((s16(R[o] | R[o + 1] << 8), s16(R[o + 2] | R[o + 3] << 8)))
T8E05 = R[off(0x808E05):off(0x808E05) + 512]  # q = $100 reads past


def ang(dx, dy):
    """80:8D00 per docs/physics.md (quadrant table), 10-bit."""
    ax, ay = abs(dx), abs(dy)
    if ay < ax:
        t = T8E05[(ay << 8) // ax]
        if dx >= 0 and dy >= 0:
            a = t
        elif dx < 0 and dy >= 0:
            a = 0x200 - t
        elif dx < 0:
            a = 0x200 + t
        else:
            a = 0x400 - t
    else:
        if ay == 0:
            return None
        t = T8E05[(ax << 8) // ay]
        if dx >= 0 and dy >= 0:
            a = 0x100 - t
        elif dx < 0 and dy >= 0:
            a = 0x100 + t
        elif dx < 0:
            a = 0x300 - t
        else:
            a = 0x300 + t
    return a & 0x3FF


def load():
    tr = {}
    hdr = None
    for ln in open(os.path.join(REF, "phys_trace.txt")):
        if ln.startswith("# frame"):
            hdr = ln[2:].split()
            continue
        if ln.startswith("#"):
            continue
        f = ln.split()
        row = dict(zip(hdr, f))
        tr[int(row["frame"])] = {k: int(v, 16) for k, v in row.items()
                                 if k not in ("frame", "d")}
    nodes = {}
    for ln in open(os.path.join(REF, "nodes.txt")):
        if ln.startswith("#"):
            continue
        head, _, rest = ln.partition("[")
        fr, d, n = head.split()
        ns = []
        for grp in ("[" + rest).split("["):
            grp = grp.strip().rstrip("]").strip()
            if not grp:
                continue
            ns.append([int(v, 16) for v in grp.split()])
        nodes[int(fr)] = (int(n), ns)
    return tr, nodes


def main():
    tr, nodes = load()
    ok1 = bad1 = 0
    bad1l = []
    for fr, (n, ns) in sorted(nodes.items()):
        if len(ns) < 2:
            continue
        a = ns[0][4] & 0xFC
        d = (s16(ns[1][0] - ns[0][0]), s16(ns[1][1] - ns[0][1]))
        if d == DC35[a >> 2]:
            ok1 += 1
        else:
            bad1 += 1
            bad1l.append((fr, a, d, DC35[a >> 2], hex(tr[fr]["0608"])))
    print(f"node1-node0 == DC35[a]: {ok1} ok, {bad1} differ")
    for b in bad1l[:20]:
        print("  ", b)

    ok = bad = 0
    badl = []
    frames = sorted(nodes)
    for fr in frames:
        if fr - 1 not in nodes or fr not in tr or fr - 1 not in tr:
            continue
        st = tr[fr]["0608"] & 0xE000
        stp = tr[fr - 1]["0608"] & 0xE000
        if st not in (0xA000, 0xC000) or stp != st:
            continue
        n, ns = nodes[fr]
        np_, nsp = nodes[fr - 1]
        if n != np_:
            continue
        a0 = nsp[0][4] & 0xFF
        if n >= 2:
            x2, y2 = ns[2][0], ns[2][1]
        else:
            x2 = (tr[fr]["040C"] - (tr[fr]["0400"] & 1)) & 0xFFFF
            y2 = tr[fr]["040E"]
        dx = s16(x2 - ns[0][0])
        dy = s16(y2 - ns[0][1])
        a10 = ang(dx, dy)
        if a10 is None:
            continue
        t = ((a10 + 8) >> 2) & 0xFC
        d = ((a0 & 0xFC) - t) & 0xFC
        if d & 0x80:
            s = min(((0x100 - d) & 0xFFFF) >> 2, 3)
            new = (a0 + 4 * s) & 0xFC
        else:
            s = min(d >> 2, 3)
            new = (a0 - 4 * s) & 0xFC
        got = ns[0][4] & 0xFF
        if got == new:
            ok += 1
        else:
            bad += 1
            badl.append((fr, hex(st), f"a0={a0:02X} t={t:02X} pred={new:02X} "
                         f"got={got:02X}"))
    print(f"DB23 rule (free frames assumed): {ok} match, {bad} differ")
    for b in badl[:40]:
        print("  ", b)

    # retract frames (state $8000): $86 = 8D00(old N1 - old N2) & $3FF
    # (80:C1A6-C1DF); 80:DAD2 turns a toward ((($86+$208)>>2)&$FC).
    ok = bad = 0
    badl = []
    for fr in frames:
        if fr - 1 not in nodes or fr not in tr:
            continue
        if tr[fr]["0608"] & 0xE000 != 0x8000:
            continue
        if fr - 1 not in tr or tr[fr - 1]["0608"] & 0xE000 != 0x8000:
            continue  # release frame: the solve ran in the hooked state
        np_, nsp = nodes[fr - 1]
        if len(nsp) < 2 or np_ != nodes[fr][0]:
            continue  # a node was removed by 80:C0FA-C165 this frame
        if np_ >= 2:
            x2, y2 = nsp[2][0], nsp[2][1]
        else:
            x2 = (tr[fr - 1]["040C"] - (tr[fr - 1]["0400"] & 1)) & 0xFFFF
            y2 = tr[fr - 1]["040E"]
        a10 = ang(s16(nsp[1][0] - x2), s16(nsp[1][1] - y2))
        if a10 is None:
            continue
        r86 = a10 & 0x3FF
        t = (((r86 + 0x208) & 0xFFFF) >> 2) & 0xFC
        a = nsp[0][4] & 0xFF
        d = (t - a) & 0xFC
        if d == 0:
            new = t
        else:
            e = (d + 0x20) & 0xFF
            if e < 0x41:
                new = t
            elif not e & 0x80:
                new = (a + 0x20) & 0xFC
            else:
                new = (a - 0x20) & 0xFC
        got = nodes[fr][1][0][4] & 0xFF if len(nodes[fr][1]) else None
        if got == new:
            ok += 1
        else:
            bad += 1
            badl.append((fr, f"a={a:02X} t={t:02X} pred={new:02X} got={got}"))
    print(f"DAD2 rule on retract frames: {ok} match, {bad} differ")
    for b in badl[:20]:
        print("  ", b)


if __name__ == "__main__":
    main()
