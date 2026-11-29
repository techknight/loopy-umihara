# Umihara Kawase for the Casio Loopy
# Copyright (C) 2026 Derek Quenneville
# SPDX-License-Identifier: GPL-2.0-or-later
"""Diff WRAM dumps from the BizHawk discovery scripts.

Usage: python3 wramdiff.py base.bin other.bin [more.bin ...]

Reports changed byte ranges (clustered with a small gap tolerance) between
the base dump and each other dump -- the fastest way to spot where the game
keeps its dynamic state (grid, projectile, RNG, score).
"""

from __future__ import annotations

import sys


def clusters(a: bytes, b: bytes, gap: int = 8):
    """Yield (start, end) ranges where a and b differ, merging runs closer
    than `gap` bytes."""
    diff = [i for i in range(min(len(a), len(b))) if a[i] != b[i]]
    if not diff:
        return
    start = prev = diff[0]
    for i in diff[1:]:
        if i - prev > gap:
            yield (start, prev + 1)
            start = i
        prev = i
    yield (start, prev + 1)


def hexrow(data: bytes, start: int, end: int) -> str:
    return " ".join(f"{x:02x}" for x in data[start:end])


def main():
    if len(sys.argv) < 3:
        sys.exit(__doc__)
    with open(sys.argv[1], "rb") as f:
        base = f.read()
    for path in sys.argv[2:]:
        with open(path, "rb") as f:
            other = f.read()
        print(f"== {sys.argv[1]} vs {path}")
        total = 0
        for start, end in clusters(base, other):
            n = end - start
            total += n
            if n <= 32:
                print(f"  {start:06x}..{end:06x} ({n:4}): "
                      f"{hexrow(base, start, end)}  ->  "
                      f"{hexrow(other, start, end)}")
            else:
                print(f"  {start:06x}..{end:06x} ({n:4}): (large)")
        print(f"  total changed bytes: {total}")


if __name__ == "__main__":
    main()
