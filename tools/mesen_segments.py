#!/usr/bin/env python3
# Umihara Kawase for the Casio Loopy
# Copyright (C) 2026 Derek Quenneville
# SPDX-License-Identifier: GPL-2.0-or-later
"""Run mesen/wram_trace.lua on the original in segments and join the traces.

Mesen's test runner stops a long script by itself (around 26000 frames of
this trace, fewer with more work per frame), so a long run is made of
segments. Each segment ends by writing a save state (STATE_OUT); the next
loads it (STATE, FRAME_BASE, STATE_FC) and carries on from the same frame
with the same frame numbering, input schedule and hashes.

  mesen_segments.py OUT_NAME LAST [--seg N] [--input SCHEDULE] [--shot-every N --shot-tag TAG]

OUT_NAME is written to ../ref/OUT_NAME. INPUT is the Mesen form
("420:1000,426:0,..."); --input-file takes a test/input schedule file.
Verification tooling only (docs/methodology.md).
"""
import argparse
import os
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.normpath(os.path.join(HERE, ".."))
REF = os.path.normpath(os.path.join(REPO, "..", "ref"))


def schedule_from_file(path):
    parts = []
    for line in open(path, encoding="utf-8"):
        line = line.strip()
        if not line or line.startswith("#"):
            continue
        f, v = line.split()
        parts.append(f"{int(f)}:{int(v, 16):X}")
    return ",".join(parts)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("out_name")
    ap.add_argument("last", type=int)
    ap.add_argument("--seg", type=int, default=20000)
    ap.add_argument("--input")
    ap.add_argument("--input-file")
    ap.add_argument("--shot-every", type=int)
    ap.add_argument("--shot-tag")
    ap.add_argument("--timeout", type=float, default=3600)
    args = ap.parse_args()

    sched = args.input or (schedule_from_file(args.input_file) if args.input_file else None)
    state_name = f"{args.out_name}.state"
    joined = []
    base = 0
    seg = 0
    while base < args.last:
        stop = min(base + args.seg, args.last)
        part = f"{args.out_name}.part{seg}"
        for name in (part, f"{state_name}{seg}", f"{state_name}{seg}.meta"):
            p = os.path.join(REF, name)
            if os.path.exists(p):
                os.unlink(p)
        cmd = [sys.executable, os.path.join(HERE, "mesen_run.py"), os.path.join(REPO, "mesen", "wram_trace.lua"),
               "--timeout", str(args.timeout),
               "--define", f"STOP_FRAME={stop}", "--define", f"OUT_NAME={part}",
               "--define", f"STATE_OUT={state_name}{seg}"]
        if sched:
            cmd += ["--define", f"INPUT={sched}"]
        if args.shot_every:
            cmd += ["--define", f"SHOT_EVERY={args.shot_every}", "--define", f"SHOT_TAG={args.shot_tag or args.out_name}"]
        if seg > 0:
            prev = f"{state_name}{seg - 1}"
            frame_base, fc = open(os.path.join(REF, prev + ".meta")).read().split()
            cmd += ["--define-file", f"STATE={os.path.join(REF, prev)}",
                    "--define", f"FRAME_BASE={frame_base}", "--define", f"STATE_FC={fc}"]
        r = subprocess.run(cmd, capture_output=True, text=True)
        lines = [l for l in open(os.path.join(REF, part)) if not l.startswith("#")] if os.path.exists(os.path.join(REF, part)) else []
        got = int(lines[-1].split()[0]) if lines else base
        print(f"segment {seg}: frames {base + 1}-{stop}, got to {got} (exit {r.returncode})")
        if got != stop:
            sys.stderr.write(r.stdout[-2000:] + r.stderr[-2000:])
            sys.exit(f"segment {seg} stopped at {got}; use a smaller --seg")
        if seg == 0:
            joined.append(open(os.path.join(REF, part)).readline())
        joined += lines
        base = stop
        seg += 1
    with open(os.path.join(REF, args.out_name), "w", newline="\n") as f:
        f.writelines(joined)
    print(f"wrote {os.path.join(REF, args.out_name)} ({len(joined) - 1} frames, {seg} segments)")


if __name__ == "__main__":
    main()
