# Umihara Kawase for the Casio Loopy
# Copyright (C) 2026 Derek Quenneville
# SPDX-License-Identifier: GPL-2.0-or-later
"""Check cited by docs/physics.md §3 "Deaths", "Fall (80:AB26-ABF9)": the two
FALL steps after 80:9170 (fell out of the field). For each $0420 the player
update can leave at 80:9E07 it prints y = ($0420 - $92) & $FE, the byte read
at 80:ABFA + y (on a floor) or 80:AC02 + y (in the air) and what the step
does with it (80:ABE4-ABF6, $043E = 0 from 80:9104), then the same for the
second step. The table bytes are read from the ROM at run time.

  python tools/physcheck/fall_table_reads.py
"""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from romutil import rb  # noqa: E402

# $0420 at 80:9E07 on the air path (docs/physics.md §3 "Deaths"):
#   80:98DB-98E3 air control: $2C + 2 * ((min($0426 + 1, $F) >> 1) >> 1)
#   80:9DE7 knockback, high byte != 0: 80:9DEB bytes; 80:9DF1-9DFE: $3E / $40
AIR = [0x2C, 0x2E, 0x30, 0x32]
KNOCK_LOW = [0x3E, 0x40]
KNOCK_HIGH = sorted({rb(0x809DEB + i) for i in range(6)})
# 80:A600 (player sprite, step 14, between the two steps): $4A + rod angle
SPRITE = [0x4A + a for a in range(0, 0x20, 2)]


def step(f420, f43e, table):
    y = (f420 - 0x92) & 0xFE
    b = rb(table + y)
    a = (f43e - b) & 0xFF
    if f43e < b:                       # borrow: two byte INCs of $0420, a = $80
        return y, b, (f420 & 0xFF00) | ((f420 + 2) & 0xFF), 0x80
    return y, b, f420, a


def main():
    for name, table in (("in the air, 80:AC02", 0x80AC02), ("on a floor, 80:ABFA", 0x80ABFA)):
        print(f"table {name}:")
        for src, vals in (("air control", AIR), ("knockback low byte", KNOCK_LOW),
                          ("knockback high byte", KNOCK_HIGH)):
            for v in vals:
                y, b, v2, e2 = step(v, 0, table)
                y2, b2, v3, e3 = step(v2, e2, table)
                print(f"  {src:20s} $0420={v:02X}: step 1 reads {table + y:06X}"
                      f" = {b:02X} -> $0420={v2:02X} $043E={e2:02X};"
                      f" step 2 reads {table + y2:06X} = {b2:02X} -> $0420={v3:02X}")
        lo = min((v - 0x92) & 0xFE for v in SPRITE)
        hi = max((v - 0x92) & 0xFE for v in SPRITE)
        print(f"  after 80:A600 ($0420 = $4A..$68): step 2 reads {table + lo:06X}-{table + hi:06X}")


if __name__ == "__main__":
    main()
