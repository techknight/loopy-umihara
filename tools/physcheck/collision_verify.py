# Umihara Kawase for the Casio Loopy
# Copyright (C) 2026 Derek Quenneville
# SPDX-License-Identifier: GPL-2.0-or-later
"""Check of docs/physics.md §4 "Collision verification": replays the calls
logged by mesen/collision_log_probe.lua (and, with a file name, the
randomised calls of mesen/collision_fuzz_probe.lua) through
tools/physcheck/collision_model.py and compares every output.

  python tools/physcheck/collision_verify.py <ref>/re-physics/collision
  python tools/physcheck/collision_verify.py <ref>/re-physics/collision fuzz_8b82.txt
"""
import collections
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import collision_model as model  # noqa: E402

REF = None


def parse_win(s):
    mem = {}
    for part in s.split(","):
        if not part:
            continue
        a, h = part.split(":")
        a = int(a, 16)
        for i in range(0, len(h), 2):
            if h[i:i + 2] != "--":
                mem[a + i // 2] = int(h[i:i + 2], 16)
    return mem


def getter(mem):
    def g(a):
        return mem[a]
    return g


def v8b82(fname="coll_8b82.txt"):
    ok = bad = miss = 0
    paths = collections.Counter()
    callers = collections.Counter()
    a8aa_changed = 0
    shown = 0
    for line in open(os.path.join(REF, fname)):
        head, win, out = line.strip().split(" | ")
        f, ret, a0, a2, a4, a6, a8, aa = head.split()
        a0, a2, a4, a6, a8, aa = (int(v, 16) for v in (a0, a2, a4, a6, a8, aa))
        o = out.split()
        ca, oa2, oa4, oa6, oa8, oaa, npass = (int(v, 16) for v in o[1:7]) + (int(o[7]),) \
            if False else (*(int(v, 16) for v in o[1:7]), int(o[7]))
        callers[ret] += 1
        if (oa8, oaa) != (a8, aa):
            a8aa_changed += 1
        mem = parse_win(win[4:])
        try:
            r = model.move(getter(mem), a2, a4, a6, a8, aa)
        except KeyError as e:
            miss += 1
            continue
        got = (r["CA"], r["A2"], r["A4"], r["A6"], r["passes"])
        exp = (ca, oa2, oa4, oa6, npass)
        if got == exp:
            ok += 1
            for t in set(r["path"]):
                paths[t] += 1
        else:
            bad += 1
            if shown < 15:
                shown += 1
                print("MISMATCH f", f, "ret", ret, "in A2 %04X A4 %04X A6 %04X A8 %04X AA %04X" % (a2, a4, a6, a8, aa))
                print("   exp CA %04X A2 %04X A4 %04X A6 %04X passes %d" % exp)
                print("   got CA %04X A2 %04X A4 %04X A6 %04X passes %d" % got, r["path"])
    print(f"8B82: ok {ok} bad {bad} window-miss {miss}; A8/AA changed by call: {a8aa_changed}")
    print("  callers (return address pushed by JSL):",
          ", ".join(f"{k}:{v}" for k, v in sorted(callers.items())))
    print("  paths:", dict(paths))


def v89c0():
    ok = bad = miss = 0
    res = collections.Counter()
    for line in open(os.path.join(REF, "coll_89c0.txt")):
        head, win, out = line.strip().split(" | ")
        f, a2, a4, a6 = head.split()
        a2, a4, a6 = (int(v, 16) for v in (a2, a4, a6))
        exp = int(out.split()[1], 16)
        mem = parse_win(win[4:])
        try:
            got = model.body89c0(getter(mem), a2, a4, a6)
        except KeyError:
            miss += 1
            continue
        res[exp] += 1
        if got == exp:
            ok += 1
        else:
            bad += 1
            print("89C0 MISMATCH", line.strip()[:200], "got %04X" % got)
    print(f"89C0: ok {ok} bad {bad} window-miss {miss} results {dict(res)}")


def vq():
    st = collections.defaultdict(lambda: [0, 0, 0])
    shown = collections.Counter()
    for line in open(os.path.join(REF, "coll_q.txt")):
        head, win, out = line.strip().split(" | ")
        name, f, x, y = head.split()
        x, y = int(x, 16), int(y, 16)
        oa, ox, oy = (int(v, 16) for v in out.split()[1:4])
        mem = parse_win(win[4:])
        try:
            a, rx, ry = model.q8800(getter(mem), x, y, name)
        except KeyError:
            st[name][2] += 1
            continue
        good = (a == (oa & 0xFF) and (oa >> 8) == 0)
        if rx is not None:
            good = good and rx == ox
        good = good and ry == oy
        if good:
            st[name][0] += 1
        else:
            st[name][1] += 1
            if shown[name] < 5:
                shown[name] += 1
                print("Q MISMATCH", name, "x %04X y %04X" % (x, y), "exp A %04X X %04X Y %04X" % (oa, ox, oy),
                      "got", a, rx, ry)
    for k, v in sorted(st.items()):
        print(f"{k}: ok {v[0]} bad {v[1]} window-miss {v[2]}")


if __name__ == "__main__":
    if len(sys.argv) not in (2, 3):
        sys.exit(__doc__)
    REF = sys.argv[1]
    if len(sys.argv) > 2:
        v8b82(sys.argv[2])
    else:
        v8b82()
        v89c0()
        vq()
