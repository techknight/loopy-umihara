#!/usr/bin/env python3
# Umihara Kawase for the Casio Loopy
# Copyright (C) 2026 Derek Quenneville
# SPDX-License-Identifier: GPL-2.0-or-later
"""Turn a movie's per-frame log from the emulator it was made on (BizHawk:
frame count, lag flag, $0240, ...; bizhawk/movie_log.lua) and
the movie's input (tools/tas_movie.py --hex) into a per-game-frame input
schedule: the pad word the game read on each of its frames, whatever the
emulator's lag.

The game logic depends only on the pad word of each game frame (the port,
which never lags, matches Mesen's state), so this schedule replays the
movie in Mesen (mesen/wram_trace.lua INPUT) and in the port (umhost
UM_INPUT) alike, although Mesen lags on other frames than BizHawk did (the
SPC700 handshakes).

Each frame the log does not mark as lag is one game frame, which read the
input of the frame just emulated (movie line framecount - 1). The k-th read
is fed from schedule entry k + 1, as mesen/wram_trace.lua counts (its frame
is the number of 80:80EA passes, and the pass after hook f reads entry
f + 1).

  tas_bizlog.py LOG MOVIE_HEX OUT [--lags LAGS_OUT]

OUT is in the test/input format: "frame value" lines (hex value, the SNES
pad word $4218 | $4219 << 8), one line per change. Verification tooling
only; movie and log stay in ../ref/tas/.
"""
import argparse


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("log")
    ap.add_argument("movie_hex")
    ap.add_argument("out")
    ap.add_argument("--lags", help="also write the lag frames (movie line numbers)")
    args = ap.parse_args()
    mv = open(args.movie_hex).read().strip()
    movie = [int(mv[i:i + 4], 16) for i in range(0, len(mv), 4)]
    reads = []
    lags = []
    for line in open(args.log):
        if line.startswith("#"):
            continue
        p = line.split()
        f, lag = int(p[0]), int(p[1])
        e = f - 1                       # the movie line this frame used
        if lag:
            lags.append(e)
        elif 0 <= e < len(movie):
            reads.append((e, movie[e]))
    with open(args.out, "w", encoding="ascii", newline="\n") as o:
        o.write("# per-game-frame input from %s: entry k+1 feeds the k-th pad read\n" % args.log.replace("\\", "/").split("/")[-1])
        prev = None
        for k, (e, w) in enumerate(reads, start=1):
            if w != prev:
                o.write("%d %04X\n" % (k + 1, w))
                prev = w
        # after the movie's last frame nothing is pressed (the published
        # video keeps recording, e.g. through an ending)
        if prev:
            o.write("%d 0000\n" % (len(reads) + 2))
    if args.lags:
        with open(args.lags, "w", encoding="ascii", newline="\n") as o:
            o.write(",".join(str(e) for e in lags) + "\n")
    print("%d game frames (pad reads), %d lag frames, last movie line %d" % (
        len(reads), len(lags), reads[-1][0] if reads else -1))


if __name__ == "__main__":
    main()
