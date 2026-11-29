#!/usr/bin/env python3
# Umihara Kawase for the Casio Loopy
# Copyright (C) 2026 Derek Quenneville
# SPDX-License-Identifier: GPL-2.0-or-later
"""Look things up in the dis65816.py listing (build/um.lst).

  lst.py sub BB:AAAA [--max N]     the routine at that address, up to its
                                   first RTS/RTL/RTI/JMP/JML/BRA at top
                                   level (or --max lines)
  lst.py at BB:AAAA [--before N] [--after N]
                                   a window of listing lines around an
                                   instruction
  lst.py callers BB:AAAA           instructions that JSR/JSL/JMP/JML to it
  lst.py grep REGEX [--max N]      listing lines matching REGEX

Addresses may be given with bank $00-$3F or $80-$BF; they are matched
either way. --lst picks another listing file.
"""
import argparse
import os
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
DEFAULT_LST = os.path.join(HERE, "..", "build", "um.lst")
INST = re.compile(r"^\s+([0-9A-F]{2}):([0-9A-F]{4}) ")


def norm(a):
    return a & 0x7FFFFF


def parse_addr(s):
    b, a = s.split(":")
    return norm((int(b, 16) << 16) | int(a, 16))


def inst_addr(line):
    m = INST.match(line)
    if not m:
        return None
    return norm((int(m.group(1), 16) << 16) | int(m.group(2), 16))


def find(lines, addr):
    for i, line in enumerate(lines):
        if inst_addr(line) == addr:
            return i
    sys.exit(f"lst: {addr:06X} not in listing")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("cmd", choices=["sub", "at", "callers", "grep"])
    ap.add_argument("arg")
    ap.add_argument("--lst", default=DEFAULT_LST)
    ap.add_argument("--max", type=int, default=200)
    ap.add_argument("--before", type=int, default=20)
    ap.add_argument("--after", type=int, default=20)
    args = ap.parse_args()
    lines = open(args.lst).read().splitlines()

    if args.cmd == "grep":
        rx = re.compile(args.arg)
        n = 0
        for line in lines:
            if rx.search(line):
                print(line)
                n += 1
                if n >= args.max:
                    break
        return

    addr = parse_addr(args.arg)
    if args.cmd == "at":
        i = find(lines, addr)
        print("\n".join(lines[max(0, i - args.before):i + args.after + 1]))
        return

    if args.cmd == "callers":
        pat = re.compile(r"(JSR|JSL|JMP|JML)\s+(sub|loc)_%06X\b" % addr)
        for line in lines:
            if pat.search(line):
                print(line)
        return

    i = find(lines, addr)
    if i > 0 and lines[i - 1].endswith(":"):
        i -= 1
    out = 0
    for line in lines[i:]:
        print(line)
        out += 1
        if out >= args.max:
            break
        m = re.search(r"\s(RTS|RTL|RTI|JMP|JML|BRA|BRL)\s", line)
        if m and out > 1:
            break


if __name__ == "__main__":
    main()
