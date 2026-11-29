#!/usr/bin/env python3
# Umihara Kawase for the Casio Loopy
# Copyright (C) 2026 Derek Quenneville
# SPDX-License-Identifier: GPL-2.0-or-later
"""Run mesen/census_input.lua on the original in segments, driven by an
input schedule, and join the results into one exec_mx file (first widths
per address, earliest frame) and one exec_pcs file (executed ranges), in
the formats tools/widths_from_exec.py and tools/entries_from_exec.py read.

  census_input.py OUT_DIR LAST --input-file SCHEDULE [--seg N]

Segments hand over as tools/mesen_segments.py's do (a save state and the
frame count). Verification tooling only (docs/methodology.md); results
stay outside the repository.
"""
import argparse
import os
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.normpath(os.path.join(HERE, ".."))
sys.path.insert(0, HERE)
from mesen_segments import schedule_from_file  # noqa: E402


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("out_dir")
    ap.add_argument("last", type=int)
    ap.add_argument("--input-file", required=True)
    ap.add_argument("--seg", type=int, default=6000)
    ap.add_argument("--timeout", type=float, default=3600)
    args = ap.parse_args()
    os.makedirs(args.out_dir, exist_ok=True)
    sched = schedule_from_file(args.input_file)
    first = {}
    base, seg = 0, 0
    while base < args.last:
        stop = min(base + args.seg, args.last)
        tag = "seg%d" % seg
        state = os.path.join(args.out_dir, "state%d" % seg)
        cmd = [sys.executable, os.path.join(HERE, "mesen_run.py"), os.path.join(REPO, "mesen", "census_input.lua"),
               "--ref", args.out_dir, "--timeout", str(args.timeout),
               "--define", "STOP_FRAME=%d" % stop, "--define", "OUT=" + tag,
               "--define", "STATE_OUT=state%d" % seg, "--define", "INPUT=" + sched]
        if seg > 0:
            prev = os.path.join(args.out_dir, "state%d" % (seg - 1))
            fb, fc = open(prev + ".meta").read().split()
            cmd += ["--define-file", "STATE=" + prev, "--define", "FRAME_BASE=" + fb, "--define", "STATE_FC=" + fc]
        r = subprocess.run(cmd, capture_output=True, text=True)
        mxp = os.path.join(args.out_dir, tag + "_mx.txt")
        n = 0
        if os.path.exists(mxp):
            for line in open(mxp):
                p = line.split()
                if len(p) >= 4:
                    a = int(p[0], 16)
                    n += 1
                    if a not in first or int(p[3]) < first[a][2]:
                        first[a] = (p[1], p[2], int(p[3]))
        ok = os.path.exists(state + ".meta")
        print("segment %d: frames %d-%d, %d new addresses%s" % (seg, base + 1, stop, n, "" if ok else " (no state!)"))
        if not ok:
            sys.stderr.write(r.stdout[-1500:] + r.stderr[-1500:])
            sys.exit("segment %d did not finish" % seg)
        base = stop
        seg += 1
    addrs = sorted(first)
    with open(os.path.join(args.out_dir, "exec_mx.txt"), "w", newline="\n") as f:
        for a in addrs:
            mx, mode, fr = first[a]
            f.write("%06X %s %s\n" % (a, mx, mode))
    with open(os.path.join(args.out_dir, "exec_frames_first.txt"), "w", newline="\n") as f:
        for a in addrs:
            f.write("%06X %d\n" % (a, first[a][2]))
    runs = []
    for a in addrs:
        if runs and a <= runs[-1][1] + 4:
            runs[-1][1] = a
        else:
            runs.append([a, a])
    with open(os.path.join(args.out_dir, "exec_pcs.txt"), "w", newline="\n") as f:
        for s, e in runs:
            f.write("%06X %06X\n" % (s, e))
    print("%d addresses in %d ranges -> %s" % (len(addrs), len(runs), args.out_dir))


if __name__ == "__main__":
    main()
