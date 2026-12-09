#!/usr/bin/env python3
# Umihara Kawase for the Casio Loopy
# Copyright (C) 2026 Derek Quenneville
# SPDX-License-Identifier: GPL-2.0-or-later
"""Check tools/um_demo.py's decode against a trace of the original.

Reads ref/demo_trace.txt (mesen/demo_trace.lua): one row per frame with
$0240, $0262, $0265. A frame on which the playback routine 80:8AEB ran is
one where ($0262, $0265) changed; the pad word on that frame is the
decoded demo value. Those words, in order, must equal um_demo.py's frame
stream for the demo's table entry.

  demo_check.py [--trace PATH]
"""
import argparse
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import sfc  # noqa: E402
import um_demo  # noqa: E402

TABLE_BY_PTR = None


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--trace", default=os.path.join(HERE, "..", "..", "ref", "demo_trace.txt"))
    args = ap.parse_args()
    rows = []
    for line in open(args.trace):
        if line.startswith("#"):
            continue
        f, d, pad, rng, field, p262, b264, c265, s202, s204 = line.split()
        rows.append((int(f), int(pad, 16), int(p262, 16), int(b264, 16),
                     int(c265, 16), int(field, 16)))
    if not rows:
        sys.exit("demo_check: empty trace")
    ds = um_demo.demos(sfc.require())
    start = rows[0]
    demo = next((d for d in ds if d["ptr"] == start[2] and d["bank"] == start[3]), None)
    if demo is None:
        sys.exit(f"demo_check: trace starts at {start[3]:02X}:{start[2]:04X}, not a table entry")
    expect = um_demo.frames(demo)

    calls = []
    prev = (start[2], start[4])
    for f, pad, p, b, c, field in rows[1:]:
        cur = (p, c)
        if cur != prev:
            # One call decrements the count by one (or loads a record).
            calls.append((f, pad, p, c))
        prev = cur
    n = min(len(calls), len(expect))
    bad = [(i, calls[i], expect[i]) for i in range(n) if calls[i][1] != expect[i]]
    print(f"demo {demo['index']} field ${demo['field']:02X}: "
          f"{len(calls)} playback frames traced, {len(expect)} decoded, "
          f"{n} compared, {len(bad)} differ")
    for i, (f, pad, p, c), e in bad[:10]:
        print(f"  call {i} frame {f}: traced {pad:04X} decoded {e:04X} (ptr {p:04X} count {c:02X})")
    if calls:
        print(f"  first playback frame {calls[0][0]}, last {calls[-1][0]}")
    # Frames with more than one call would show as a count dropping by 2.
    sys.exit(1 if bad else 0)


if __name__ == "__main__":
    main()
