#!/usr/bin/env python3
# Umihara Kawase for the Casio Loopy
# Copyright (C) 2026 Derek Quenneville
# SPDX-License-Identifier: GPL-2.0-or-later
"""Computes docs/physics.md §4 "Field objects (gimmicks)", "Fields": markdown
rows field ids -> object ids of slots 1-7 (record bytes $14-$1A,
81:ED0C-ED4E; pointer table 81:F218, 37-byte records) with a short name of
what each non-zero id does (names from that section's effect table). The
records are read from the ROM at run time (tools/sfc.py).

  python tools/physcheck/field_objects_table.py
"""
import os
import sys

sys.path.insert(0, os.path.normpath(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..")))
import sfc  # noqa: E402

NAME = {
    0x04: "conveyor +$20", 0x05: "conveyor -$20", 0x06: "conveyor +$40",
    0x07: "conveyor +$20 + hazard",
    0x08: "lift shaft up P=$60", 0x09: "lift shaft down P=$60",
    0x0B: "float block (sinks)", 0x0C: "switch lift",
    0x0E: "piston from above", 0x0F: "piston from below",
    0x10: "phase plates (ceiling)", 0x11: "phase plates (floor)",
    0x18: "plank bridge", 0x19: "plank bridge (breaks)",
    0x20: "float platform", 0x21: "float platform", 0x22: "current + slippery",
    0x26: "lift shaft up P=$180", 0x28: "hidden exit door",
    0x29: "hazard", 0x2A: "slippery + lure bounces", 0x2B: "hazard + lure bounces",
    0x2C: "lift shaft up P=$80", 0x2D: "lift shaft down P=$80",
    0x2E: "lift shaft up P=$80 + hazard", 0x2F: "lift shaft down P=$80 + hazard",
    0x30: "lift shaft up P=$80", 0x31: "lift shaft down P=$80",
    0x32: "lift shaft up P=$80 + hazard", 0x33: "lift shaft down P=$80 + hazard",
    0x34: "float platform", 0x35: "float platform",
    0x36: "lift shaft up P=$80", 0x37: "lift shaft down P=$80",
    0x38: "float platform", 0x39: "float platform + hazard",
    0x3A: "lift shaft up P=$A0", 0x3B: "lift shaft down P=$A0",
}


def main():
    data = sfc.require().data

    def b(a):
        return data[((a >> 16) & 0x7F) * 0x8000 + (a & 0x7FFF)]

    def w(a):
        return b(a) | b(a + 1) << 8

    groups = {}
    for i in range(64):
        groups.setdefault(w(0x81F218 + 2 * i), []).append(i)
    print("| Fields | Slots 1-7 (`$14-$1A`) | Kind t = slot t |")
    print("|--------|-----------------------|-----------------|")
    for p in sorted(groups, key=lambda p: groups[p][0]):
        ids = groups[p]
        objs = [b((0x810000 | p) + 0x14 + k) for k in range(7)]
        if not any(objs):
            continue
        fl = " ".join(f"{x:02X}" for x in ids)
        eff = "; ".join(f"{t}: {NAME.get(o, '?%02X' % o)}"
                        for t, o in enumerate(objs, 1) if o)
        print(f"| `{fl}` | `{' '.join('%02X' % o for o in objs)}` | {eff} |")
    empty = [groups[p] for p in sorted(groups, key=lambda p: groups[p][0])
             if not any(b((0x810000 | p) + 0x14 + k) for k in range(7))]
    print()
    print("No objects: " + ", ".join(
        "`" + " ".join(f"{x:02X}" for x in g) + "`" for g in empty))


if __name__ == "__main__":
    main()
