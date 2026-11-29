# Umihara Kawase for the Casio Loopy
# Copyright (C) 2026 Derek Quenneville
# SPDX-License-Identifier: GPL-2.0-or-later
"""Static check cited by docs/physics.md §4 "Pixel queries" (81:89C0 reads
$7F:4000-413F): every way the listed code can write bank $7F.

  1. long stores (STA/STZ/... $7Fxxxx[,X]);
  2. block moves (MVN/MVP) and their destination bank;
  3. writes to the WRAM port $2180-$2183;
  4. every PLB, classified by the push that feeds it (walking back over the
     pushes and pulls of the routine): PHK (code bank), an immediate pushed
     with PHA, a PHB restore, or anything else (listed).

  python tools/physcheck/bank7f_writers.py LISTING
(LISTING: a full tools/dis65816.py listing.) No ROM data is used.
"""
import collections
import os
import re
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from lstcfg import Listing, fmt  # noqa: E402

ST = {"STA", "STZ", "STX", "STY", "INC", "DEC", "ASL", "LSR", "ROL", "ROR", "TSB", "TRB"}


def main():
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    L = Listing(sys.argv[1])
    ins = L.ins
    print("long stores into bank $7F:")
    for i in ins:
        m = re.fullmatch(r"\$([0-9A-F]{6})(,X)?", i["op"])
        if i["mn"] in ST and m and int(m.group(1), 16) >> 16 == 0x7F:
            print("  ", fmt(i["addr"]), i["mn"], i["op"])
    print("block moves (destination bank = byte 1 of the instruction):")
    dests = collections.Counter()
    for i in ins:
        if i["mn"] in ("MVN", "MVP"):
            dests[i["bytes"][1]] += 1
            print("  ", fmt(i["addr"]), i["mn"], "dest $%02X src $%02X" % (i["bytes"][1], i["bytes"][2]))
    print("writes to $2180-$2183:", [fmt(i["addr"]) for i in ins if i["mn"] in ST and
                                     re.fullmatch(r"\$(00)?218[0-3](,[XY])?", i["op"])])
    cls = collections.Counter()
    other = []
    for n, i in enumerate(ins):
        if i["mn"] != "PLB":
            continue
        need, k, src = 1, n - 1, None
        while k >= 0 and n - k < 400:
            j = ins[k]
            mn = j["mn"]
            if mn in ("RTS", "RTL", "RTI", "JMP", "BRA", "JML", "BRL") and k != n - 1:
                break
            if mn in ("PHB", "PHK", "PHP"):
                sz = 1
            elif mn == "PHA":
                sz = 1 if j["m"] else 2
            elif mn in ("PHX", "PHY"):
                sz = 1 if j["x"] else 2
            elif mn in ("PHD", "PEA", "PEI", "PER"):
                sz = 2
            elif mn == "PLA":
                sz = -(1 if j["m"] else 2)
            elif mn in ("PLX", "PLY"):
                sz = -(1 if j["x"] else 2)
            elif mn in ("PLB", "PLP"):
                sz = -1
            elif mn == "PLD":
                sz = -2
            else:
                sz = 0
            if sz > 0:
                if need <= sz:
                    src = (j, sz - need)
                    break
                need -= sz
            elif sz < 0:
                need -= sz
            k -= 1
        if src is None:
            what = "epilogue (push not in the same straight-line code)"
            other.append((i, what))
        else:
            j, byte = src
            if j["mn"] == "PHK":
                what = "PHK, bank $%02X" % (j["addr"] >> 16)
            elif j["mn"] == "PHB":
                what = "PHB (restore)"
            elif j["mn"] == "PHA":
                p = ins[ins.index(j) - 1]
                m = re.fullmatch(r"#\$([0-9A-F]+)", p["op"]) if p["mn"] == "LDA" else None
                what = ("immediate $%02X" % (int(m.group(1), 16) & 0xFF)) if m else \
                    "PHA after %s %s" % (p["mn"], p["op"])
                if not m:
                    other.append((i, what))
            else:
                what = j["mn"]
                other.append((i, what))
        cls[what] += 1
    print("PLB sources:")
    for k, v in cls.most_common():
        print("  %3d %s" % (v, k))
    print("PLBs to read by hand:")
    for i, what in other:
        print("  ", fmt(i["addr"]), what)


if __name__ == "__main__":
    main()
