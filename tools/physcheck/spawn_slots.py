# Umihara Kawase for the Casio Loopy
# Copyright (C) 2026 Derek Quenneville
# SPDX-License-Identifier: GPL-2.0-or-later
"""Check cited by docs/physics.md §1 "81:CBD0 — enemy spawner" (load $04C0):
does any field map hold a spawn cell for actor slot 0? A spawn cell is a
cell 2 or 3 followed by a byte k != 0 (80:B0B7/80:B0D0 -> 80:B107); the slot
is k & 7 (80:B116). Every position is scanned, not only the pairs the walk
80:B03A meets, so a shifted walk is covered too. The 49 maps are decoded
from the ROM at run time (tools/um_fields.py).

  python tools/physcheck/spawn_slots.py
"""
import collections
import os
import sys

sys.path.insert(0, os.path.normpath(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..")))
import sfc  # noqa: E402
import um_comp  # noqa: E402
import um_fields  # noqa: E402


def main():
    rom = um_comp.Rom(sfc.require())
    themes = {}
    total = collections.Counter()
    zero = []
    for ptr, ids in sorted(um_fields.distinct_ids(rom).items(), key=lambda kv: kv[1][0]):
        c = um_fields.Field(rom, ids[0], themes).cells
        slots = collections.Counter()
        for i in range(0x0FFF):
            if c[i] in (2, 3) and c[i + 1] != 0:
                slots[c[i + 1] & 7] += 1
                if c[i + 1] & 7 == 0:
                    zero.append((ids[0], i, c[i], c[i + 1]))
        total.update(slots)
        print("fields", " ".join(f"{x:02X}" for x in ids), "slots", dict(sorted(slots.items())))
    print("all maps:", dict(sorted(total.items())))
    print("slot-0 spawn cells:", zero if zero else "none")


if __name__ == "__main__":
    main()
