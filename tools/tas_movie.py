#!/usr/bin/env python3
# Umihara Kawase for the Casio Loopy
# Copyright (C) 2026 Derek Quenneville
# SPDX-License-Identifier: GPL-2.0-or-later
"""Read a BizHawk SNES .bk2 input log (an extracted "Input Log.txt") and
turn player 1's buttons into the pad words a SNES game reads from
$4218/$4219, one per emulator frame, for tools/tas_bizlog.py.

Verification tooling only (docs/methodology.md): a published input movie
replays the original in Mesen and the port so later fields, the bosses and
an ending can be compared (docs/port-design.md "A published movie as a
reference"). The movie itself is never committed; it lives in ../ref/tas/.

  tas_movie.py LOG --hex OUT       one line: 4 hex digits per emulator
                                   frame, ($4219 << 8) | $4218
  tas_movie.py LOG --events [N]    the first N changes of the pad word
  tas_movie.py LOG --summary

$4219 bits 7..0 = B Y Select Start Up Down Left Right; $4218 bits 7..4 =
A X L R (the auto-joypad read, as the kernel reads it at 80:80FB).
"""
import argparse
import sys

# bk2 P1 column order (its LogKey): Up Down Left Right Select Start Y B X A L R
BK2_ORDER = ["Up", "Down", "Left", "Right", "Select", "Start",
             "Y", "B", "X", "A", "L", "R"]
BIT = {"B": 15, "Y": 14, "Select": 13, "Start": 12, "Up": 11, "Down": 10,
       "Left": 9, "Right": 8, "A": 7, "X": 6, "L": 5, "R": 4}


def read_log(path):
    frames = []
    console = []
    for line in open(path, encoding="utf-8"):
        if not line.startswith("|"):
            continue
        parts = line.rstrip("\n").split("|")
        console.append(parts[1])
        p1 = parts[2]
        if len(p1) != len(BK2_ORDER):
            sys.exit("tas_movie: unexpected P1 field %r" % p1)
        w = 0
        for i, name in enumerate(BK2_ORDER):
            if p1[i] != ".":
                w |= 1 << BIT[name]
        frames.append(w)
    return frames, console


def names(w):
    return "+".join(n for n in ["B", "Y", "Select", "Start", "Up", "Down", "Left",
                                "Right", "A", "X", "L", "R"] if w >> BIT[n] & 1) or "-"


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("log")
    ap.add_argument("--hex")
    ap.add_argument("--events", type=int, nargs="?", const=40)
    ap.add_argument("--summary", action="store_true")
    args = ap.parse_args()
    frames, console = read_log(args.log)
    if any(c.strip(".") for c in console):
        print("note: the movie has reset/power events", file=sys.stderr)
    if args.hex:
        with open(args.hex, "w", encoding="ascii", newline="\n") as f:
            f.write("".join("%04X" % w for w in frames))
            f.write("\n")
        print("wrote %d frames to %s" % (len(frames), args.hex))
    if args.events:
        prev = None
        n = 0
        for i, w in enumerate(frames):
            if w != prev:
                print("%6d %04X %s" % (i, w, names(w)))
                prev = w
                n += 1
                if n >= args.events:
                    break
    if args.summary:
        print("%d frames, %d with input" % (len(frames), sum(1 for w in frames if w)))


if __name__ == "__main__":
    main()
