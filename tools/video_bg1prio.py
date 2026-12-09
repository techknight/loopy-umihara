#!/usr/bin/env python3
# Umihara Kawase for the Casio Loopy
# Copyright (C) 2026 Derek Quenneville
# SPDX-License-Identifier: GPL-2.0-or-later
"""BG1 (field) priority-bit census for docs/video-design.md, decoded from the
ROM through tools/um_fields.py (field stream 80:AF87, tilemap words at
$7E:2000 with bits 0-9 tile, 10-12 palette, 13 priority, 14/15 flips).

  video_bg1prio.py [--out DIR] [--report FILE]

For each of the 49 distinct field records:
  - map cells with the priority bit, all and on non-empty tiles;
  - palettes used by low / high priority non-empty cells;
  - distinct tile numbers and 8x8 patterns (up to flips) of each class, and
    how many tile numbers appear in both;
  - palette-bank feasibility for a 4-palslot Loopy layer.
Renders (outside the repository, ROM-derived):
  DIR/prio_XX_hi.png   high-priority cells only, over black
  DIR/prio_XX_mix.png  low cells at 35% brightness, high cells full
DIR defaults to ../screenshots/video/prio; the report to
../ref/video/bg1_priority.txt.
"""
import argparse
import collections
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
TOP = os.path.normpath(os.path.join(HERE, "..", ".."))
sys.path.insert(0, HERE)
import um_comp  # noqa: E402
import um_fields as uf  # noqa: E402


def census(f):
    empty = set()
    for w in f.words:
        d = f.tile_pixels(w & 0x3FF)
        if d is not None and not any(uf.flips(d)[0]):
            empty.add(w & 0x3FF)
    cls = {0: collections.Counter(), 1: collections.Counter()}
    pal = {0: collections.Counter(), 1: collections.Counter()}
    pats = {0: set(), 1: set()}
    pp = {0: set(), 1: set()}
    allprio = 0
    for w in f.words:
        p = w >> 13 & 1
        allprio += p
        t = w & 0x3FF
        if t in empty or f.tile_pixels(t) is None:
            continue
        cls[p][t] += 1
        pal[p][w >> 10 & 7] += 1
        c = min(uf.flips(f.tile_pixels(t)))
        pats[p].add(c)
        pp[p].add((c, w >> 10 & 7))
    return {
        "empty": empty,
        "prio_all": allprio,
        "cells": {p: sum(cls[p].values()) for p in (0, 1)},
        "tiles": {p: len(cls[p]) for p in (0, 1)},
        "both": len(set(cls[0]) & set(cls[1])),
        "pats": {p: len(pats[p]) for p in (0, 1)},
        "patpal": {p: len(pp[p]) for p in (0, 1)},
        "pal": pal,
        "union_tiles": len(set(cls[0]) | set(cls[1])),
    }


def render(f, path_hi, path_mix):
    from PIL import Image
    hi = Image.new("RGB", (512, 512))
    mix = Image.new("RGB", (512, 512))
    ph, pm = hi.load(), mix.load()
    bd = uf.rgb(f.cgram.get(0))
    for y in range(512):
        for x in range(512):
            pm[x, y] = tuple(v * 35 // 100 for v in bd)
    for r in range(64):
        for c in range(64):
            w = f.words[r * 64 + c]
            pix = f.tile_pixels(w & 0x3FF)
            if pix is None:
                continue
            blk = uf.tile_block(pix, w)
            p = w >> 13 & 1
            for y in range(8):
                for x in range(8):
                    v = blk[y][x]
                    if v is None:
                        continue
                    col = uf.rgb(f.cgram.get(v))
                    if p:
                        ph[c * 8 + x, r * 8 + y] = col
                        pm[c * 8 + x, r * 8 + y] = col
                    else:
                        pm[c * 8 + x, r * 8 + y] = tuple(k * 35 // 100 for k in col)
    hi.save(path_hi)
    mix.save(path_mix)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--out", default=os.path.join(TOP, "screenshots", "video", "prio"))
    ap.add_argument("--report", default=os.path.join(TOP, "ref", "video", "bg1_priority.txt"))
    ap.add_argument("--no-png", action="store_true")
    args = ap.parse_args()
    rom = um_comp.Rom()
    os.makedirs(args.out, exist_ok=True)
    os.makedirs(os.path.dirname(args.report), exist_ok=True)
    themes = {}
    L = []
    L.append("# BG1 priority census (tools/video_bg1prio.py). ROM-derived: keep outside the repository.")
    L.append("# id theme | prio cells (all, non-empty) | low non-empty cells | tiles lo/hi/both/union | "
             "patterns(flip-folded) lo/hi | (pattern,pal) lo/hi | palettes lo {pal:cells} | palettes hi | union")
    agg = collections.Counter()
    worst = {}
    for p, ids in sorted(uf.distinct_ids(rom).items(), key=lambda z: z[1][0]):
        f = uf.Field(rom, ids[0], themes)
        s = census(f)
        plo = dict(sorted(s["pal"][0].items()))
        phi = dict(sorted(s["pal"][1].items()))
        uni = sorted(set(plo) | set(phi))
        L.append("%02X t%d | %4d %4d | %4d | %3d/%3d/%3d/%3d | %3d/%3d | %3d/%3d | %s | %s | %s" % (
            f.id, f.theme_index, s["prio_all"], s["cells"][1], s["cells"][0],
            s["tiles"][0], s["tiles"][1], s["both"], s["union_tiles"], s["pats"][0], s["pats"][1],
            s["patpal"][0], s["patpal"][1], plo, phi, uni))
        agg["fields"] += 1
        agg["with_prio"] += 1 if s["cells"][1] else 0
        agg["lo_pal_gt4"] += 1 if len(plo) > 4 else 0
        agg["hi_pal_gt4"] += 1 if len(phi) > 4 else 0
        agg["union_gt4"] += 1 if len(uni) > 4 else 0
        for k, v in (("prio_cells", s["cells"][1]), ("lo_pals", len(plo)), ("hi_pals", len(phi)),
                     ("union_pals", len(uni)), ("hi_tiles", s["tiles"][1]), ("union_tiles", s["union_tiles"]),
                     ("both", s["both"]), ("uploaded", f.count)):
            if k not in worst or v > worst[k][0]:
                worst[k] = (v, f.id)
        if not args.no_png:
            render(f, os.path.join(args.out, "prio_%02X_hi.png" % f.id),
                   os.path.join(args.out, "prio_%02X_mix.png" % f.id))
    L.append("")
    L.append("# summary")
    L.append("fields %d, with priority cells on non-empty tiles %d" % (agg["fields"], agg["with_prio"]))
    L.append("fields whose low cells use >4 palettes: %d; high cells >4: %d; union >4: %d" % (
        agg["lo_pal_gt4"], agg["hi_pal_gt4"], agg["union_gt4"]))
    for k in sorted(worst):
        L.append("max %s = %d (field %02X)" % (k, worst[k][0], worst[k][1]))
    txt = "\n".join(L) + "\n"
    with open(args.report, "w", encoding="utf-8", newline="\n") as fh:
        fh.write(txt)
    print(txt)


if __name__ == "__main__":
    main()
