#!/usr/bin/env python3
# Umihara Kawase for the Casio Loopy
# Copyright (C) 2026 Derek Quenneville
# SPDX-License-Identifier: GPL-2.0-or-later
"""The data bank each instruction was seen running with, for the generator.

Reads ref/exec_db.txt (mesen/exec_db.lua on the original) and writes
tools/um_db.txt: one line "addr db" for every instruction that only ever
ran with one data bank. Instructions that ran with more than one are left
out, so the generator keeps testing DB for them.

Like tools/um_widths.txt, this is census data about the user's ROM:
addresses and bank numbers, no game content. The generator treats it as a
guess to be checked, not as truth: cartridge builds use the bank directly
and host builds trap if DB is ever something else (src/snes/xlat.h
UM_DBANK), so the trace goldens catch a wrong entry.

  db_from_exec.py [--in ../ref/exec_db.txt] [-o tools/um_db.txt]
"""
import argparse
import os

HERE = os.path.dirname(os.path.abspath(__file__))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--in", dest="src", default=os.path.join(HERE, "..", "..", "ref", "exec_db.txt"))
    ap.add_argument("-o", "--out", default=os.path.join(HERE, "um_db.txt"))
    args = ap.parse_args()

    single, multi = {}, 0
    for line in open(args.src, encoding="utf-8"):
        if line.startswith("#") or not line.strip():
            continue
        a, vals = line.split()
        parts = vals.split(",")
        if len(parts) == 1:
            single[int(a, 16)] = int(parts[0], 16)
        else:
            multi += 1
    with open(args.out, "w", newline="\n") as f:
        f.write("# Data bank per instruction, from mesen/exec_db.lua on the original\n")
        f.write("# (tools/db_from_exec.py). Only instructions seen with one bank;\n")
        f.write(f"# {multi} ran with more than one and keep the run-time test.\n")
        for a in sorted(single):
            f.write(f"{a:06X} {single[a]:02X}\n")
    print(f"wrote {args.out}: {len(single)} instructions with one data bank, {multi} with several")


if __name__ == "__main__":
    main()
