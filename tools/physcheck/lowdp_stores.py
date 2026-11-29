# Umihara Kawase for the Casio Loopy
# Copyright (C) 2026 Derek Quenneville
# SPDX-License-Identifier: GPL-2.0-or-later
"""Static check cited by docs/physics.md §4 "Phase plates" (82:924E): can any
direct-page-indexed store (STA/STZ/STX/STY/INC/DEC/ASL/LSR/ROL/ROR dp,X or
dp,Y) write WRAM $0000-$007F with D = 0?

For every such store of the full listing it takes the index register back to
its sources (within the routine, through PHX/PLX pairs, into callees' returns
and up to direct callers) and classifies them:
  - the store runs with D != 0 (80:BD29-BD67, bank $1D), or its base is
    >= $80 with an 8-bit index;
  - a constant (>= $80, or any constant with a base >= $80);
  - a load of the direct-page cells $90/$92/$94 (the dispatchers' object
    pointers). Writers of $90 that store a small value (81:CC02 = 2i,
    82:807E/82:80AC = t, 80:E3A9 = 0) are followed forward (indirect calls
    through the actor definitions 81:D3E9, the $0A00 definitions
    81:D96E-D992, the object structures 82:A75B, the parameter blocks of
    81:B42F, and the jump tables) to show that none reaches such a load;
  - the remaining sources are listed as the residue, with the manual readings
    of docs/physics.md applied (SAFE_* below, each with its addresses).

  python tools/physcheck/lowdp_stores.py LISTING
(LISTING: a full tools/dis65816.py listing traced from every entry file.)
The definition and structure tables are read from the ROM at run time.
"""
import collections
import os
import re
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from lstcfg import Listing, fmt, d_nonzero  # noqa: E402
from romutil import rw  # noqa: E402

STO = {"STA", "STZ", "STX", "STY", "INC", "DEC", "ASL", "LSR", "ROL", "ROR"}
SMALL90 = [0x81CC02, 0x82807E, 0x8280AC, 0x80E3A9]
# Manual readings (docs/physics.md §4 "Phase plates", 82:924E):
# TAX/TAY sources that are pointer arithmetic on node/slot/piece/workspace
# pointers or immediates >= $0280.
SAFE_TAX = {0x8080AA, 0x80C143, 0x80C85F, 0x80C9F3, 0x80CA2D, 0x80CA9E, 0x80CACA, 0x80CBDC,
            0x80CC18, 0x80D6F3, 0x80D710, 0x80D87A, 0x80D9CC, 0x81A132, 0x81A175, 0x81CCA2,
            0x81CCC5, 0x81D9A2, 0x8293E8, 0x829A05, 0x829A85, 0x829AA0, 0x829AEC, 0x829C91,
            0x829E29, 0x829F27, 0x828175, 0x829355, 0x829B46, 0x82A0E1, 0x81D38B, 0x81E76B,
            0x80BD75}
# line-dot renderer cells holding the tile pointer of 80:BCB7 (80:B8B0, 80:B9BD, 80:B944)
SAFE_DP_AT = {(0x80B97D, 0x80), (0x80BA8B, 0x80), (0x80B9C5, 0xC4), (0x80BA30, 0xC4),
              (0x80BAD3, 0xC4), (0x80BB3D, 0xC4), (0x80B94B, 0xD2), (0x80BC92, 0xD2)}
# sources that only flow on a carry-set (failure) exit whose callers skip the
# stores: 80:BCB7 (80:B8AC), 81:CEC1 (81:CEA3, 81:CEB6), 81:CE49 (81:CE1A)
CARRY_EXIT = {0x80B8A6, 0x8193E4, 0x819434, 0x81946B, 0x81949B, 0x8194D6, 0x81CD9F, 0x81CDBC,
              0x81CBFF}


def words(addr, n):
    return [rw(addr + 2 * k) for k in range(n)]


def dispatch_targets(L):
    adefs = words(0x81D3E9, 64)
    odefs = words(0x82A75B, 64)

    def field(defs, bank, off):
        out = set()
        for d in defs:
            v = rw((bank << 16) | (d + off))
            if v >= 0x8000:
                out.add((bank << 16) | v)
        return out

    T = {}
    for site, off in ((0x819AEC, 0), (0x819C6C, 0), (0x81B3D6, 0), (0x81CC7E, 2), (0x81CDFE, 2),
                      (0x819C8B, 4), (0x819E58, 4), (0x819FF8, 4), (0x81A090, 4), (0x819C59, 6),
                      (0x81CC92, 0x16), (0x819DA7, 0x1A), (0x819B9B, 0x1C)):
        T[site] = field(adefs, 0x81, off)
    T[0x81DA43] = {0x810000 | rw(0x81D96E + 6 * k) for k in range(7)}
    blocks = (0x81B415, 0x81B3F1, 0x81B3FD, 0x81B409)
    T[0x81B481] = {0x810000 | rw(p + 4) for p in blocks}
    T[0x81B4E4] = {0x810000 | rw(p + 2) for p in blocks}
    for site, off in ((0x828080, 2), (0x8280AE, 4), (0x8280DD, 0), (0x828147, 8), (0x828595, 6)):
        T[site] = field(odefs, 0x82, off)
    imm = collections.defaultdict(set)
    order = [i["addr"] for i in L.ins]
    for k in range(1, len(order)):
        i, p = L.at[order[k]], L.at[order[k - 1]]
        m = re.fullmatch(r"\$([0-9A-F]{2})", i["op"])
        if i["mn"] == "STA" and m and p["mn"] == "LDA" and p["op"].startswith("#$"):
            v = int(p["op"][2:], 16)
            if v >= 0x8000:
                imm[(order[k] >> 16, int(m.group(1), 16))].add((order[k] & 0xFF0000) | v)
    for site in (0x828C34, 0x828E21):
        T[site] = imm[(0x82, 0x94)]
    for site in (0x828C73, 0x828CAD):
        T[site] = imm[(0x82, 0x96)]
    for site in (0x808F8F, 0x809006):
        T[site] = imm[(0x80, 0x83)]
    T[0x80B052] = {0x800000 | w for w in words(0x80B082, 4)}
    T[0x82AC82] = {0x82AD8A, 0x82AD77, 0x82AD5B}   # 82:AB17-AB2A store these in $96
    T[0x82B38F] = imm[(0x82, 0x90)]
    T[0x82B512] = imm[(0x82, 0x92)]
    T[0x82B5CB] = {0x820000 | w for w in words(0x82B5DE, 3)}
    T[0x82B5D0] = {0x820000 | w for w in words(0x82B5E4, 3)}
    for site, (tab, n) in {0x80B8C1: (0x80B8C4, 4), 0x80CB48: (0x80CB4B, 8), 0x80CC96: (0x80CC99, 4),
                           0x80D0A4: (0x80D0A7, 4), 0x80D581: (0x80D5A3, 4), 0x80DE54: (0x80DE57, 4),
                           0x81DD78: (0x81DD7B, 8)}.items():
        T[site] = {(site & 0xFF0000) | w for w in words(tab, n)}
    return T


def expand(L, root, reg, depth, seen):
    if depth > 6 or (root, reg) in seen:
        return set()
    seen = seen | {(root, reg)}
    if root[0] == "entry":
        cs = L.callers.get(root[1])
        if not cs:
            return {root}
        out = set()
        for c in cs:
            for r in L.local(c, reg):
                out |= expand(L, r, reg, depth + 1, seen)
        return out
    if root[0] == "call":
        out = set()
        for ret in L.returns_of(root[2]):
            for r in L.local(ret, reg):
                if r[0] == "entry" and r[1] == root[2]:
                    for r2 in L.local(root[1], reg):
                        out |= expand(L, r2, reg, depth + 1, seen)
                else:
                    out |= expand(L, r, reg, depth + 1, seen)
        return out
    if root[0] == "step":
        return set()
    return {root}


def taint(L, T, w, cell, loads):
    def entries_of(a, memo={}):
        if a in memo:
            return memo[a]
        out, work, vis = set(), [a], set()
        while work:
            b = work.pop()
            if b in vis:
                continue
            vis.add(b)
            if b in L.callers:
                out.add(b)
            for p in L.pred.get(b, []):
                if L.at[p]["mn"] not in ("RTS", "RTL"):
                    work.append(p)
        memo[a] = out
        return out

    seen, hits = set(), set()
    work = [(w + len(L.at[w]["bytes"]), 0)]
    while work:
        a, dep = work.pop()
        if (a, dep) in seen or a not in L.at:
            continue
        seen.add((a, dep))
        i = L.at[a]
        if L.writes_cell(i, cell) == "full":
            continue
        if i["mn"] in ("LDX", "LDY") and i["op"] == "$%02X" % cell and (a, cell) in loads:
            hits.add(a)
        if i["mn"] in ("RTS", "RTL", "RTI"):
            if dep == 0:
                for e in entries_of(a):
                    for c in L.callers.get(e, []):
                        work.append((c + len(L.at[c]["bytes"]), 0))
            continue
        tg = T.get(a, set())
        if a in L.calls:
            if L.calls[a] is not None:
                work.append((L.calls[a], 1))
            for t2 in tg:
                work.append((t2, 1))
        elif i["mn"] in ("JMP", "JML"):
            for t2 in tg:
                work.append((t2, dep))
        for s in L.succ.get(a, []):
            work.append((s, dep))
    return hits


def main():
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    L = Listing(sys.argv[1])
    T = dispatch_targets(L)
    ind = set()
    for v in T.values():
        ind |= v
    L.entries = {s for s in L.subs if s in ind or s in L.callers or not L.pred.get(s)}
    rows = []
    for i in L.ins:
        if i["mn"] not in STO:
            continue
        m = re.fullmatch(r"\$([0-9A-F]{2}),([XY])", i["op"])
        if m:
            rows.append((i["addr"], int(m.group(1), 16), m.group(2), i["x"]))
    print(f"{len(rows)} direct-page-indexed stores")
    loads = set()
    per = []
    for a, b, r, x in rows:
        final = set()
        for d in L.local(a, r):
            final |= expand(L, d, r, 0, frozenset())
        per.append((a, b, r, x, final))
        for d in final:
            if d[0] == "dp":
                loads.add((d[1], d[2]))
    for w in SMALL90:
        hits = taint(L, T, w, 0x90, loads)
        print(f"$90 written with a small value at {fmt(w)}: reaches {len(hits)} index loads"
              + ("" if not hits else ": " + " ".join(fmt(h) for h in sorted(hits))))
    cnt = collections.Counter()
    res = collections.defaultdict(list)
    for a, b, r, x, final in per:
        if d_nonzero(a):
            cnt["D != 0"] += 1
            continue
        if b >= 0x80 and x:
            cnt["base >= $80, 8-bit index"] += 1
            continue
        bad = []
        for d in final:
            if d[0] == "const" and (d[2] >= 0x80 or b >= 0x80):
                continue
            if d[0] == "dp" and (d[2] in (0x90, 0x92, 0x94) or (d[1], d[2]) in SAFE_DP_AT):
                continue
            if d[0] == "tax" and d[1] in SAFE_TAX:
                continue
            if d[0] in ("const", "tax") and d[1] in CARRY_EXIT:
                continue
            bad.append(d)
        if not bad:
            cnt["bounded by the classification"] += 1
            continue
        cnt["residue"] += 1
        for d in bad:
            key = (d[0],) + tuple(fmt(v) if isinstance(v, int) and v > 0xFFFF else
                                  (f"${v:02X}" if isinstance(v, int) else v) for v in d[1:])
            res[key].append((a, b))
    for k, v in cnt.items():
        print(f"{v:5d}  {k}")
    for k, v in sorted(res.items(), key=str):
        print("  residue source", " ".join(k), "->", len(v), "stores:",
              " ".join(f"{fmt(a)}(${b:02X})" for a, b in v[:12]))


if __name__ == "__main__":
    main()
