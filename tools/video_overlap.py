#!/usr/bin/env python3
# Umihara Kawase for the Casio Loopy
# Copyright (C) 2026 Derek Quenneville
# SPDX-License-Identifier: GPL-2.0-or-later
"""Which SNES priority relations are visible during the attract demos, for
the layer mapping in docs/video-design.md.

  video_overlap.py [RUNDIR ...]

Per playback frame of mesen/video_frames.lua logs (OAM as displayed, BG1
scroll from the previous frame's $0210/$0212 shadow, uploaded by the NMI
80:83AE), using sprite rectangles (an upper bound; sprite pixel opacity is
not modelled):

  A  priority-2 sprite area under opaque BG1 high-priority pixels (field
     from the ROM, tools/um_fields.py) -- needs field-high above OBJ;
  B  priority-3 sprite area over opaque BG1 high-priority pixels -- needs
     OBJ prio 3 above field-high (else prio 3 could share prio 2's layer);
  C  sprite area under opaque HUD pixels (BG3 rows 13 and 15, priority set,
     lines 64-79 / 144-151 from the HDMA head 80:E5A3 and the BG3 scroll
     table 80:E5B6) and under the wave row (8 lines above the water line on
     even frames, 80:E6D7);
  D  overlapping sprite pairs where the one in front by OAM order (with the
     priority rotation start ($0236 >> 1) & $7F from 80:9066 / 80:83C7) has
     priority 2 and the one behind has priority 3.
Also: OAM index groups and tiles of priority-3 sprites; OBJ 8x8 cells and
palettes in use per frame, by priority class.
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
import video_frames as vf  # noqa: E402
import video_layers as vl  # noqa: E402


def hi_mask(f):
    m = [bytearray(512) for _ in range(512)]
    for r in range(64):
        for c in range(64):
            w = f.words[r * 64 + c]
            if not w & 0x2000:
                continue
            pix = f.tile_pixels(w & 0x3FF)
            if pix is None:
                continue
            blk = uf.tile_block(pix, w)
            for y in range(8):
                for x in range(8):
                    if blk[y][x] is not None:
                        m[r * 8 + y][c * 8 + x] = 1
    return m


def hud_mask(run):
    """Screen mask of opaque HUD pixels from the d=400 VRAM dump: BG3 map
    rows 13 and 15 (word $0400 + 32*row), 2bpp chars, shown on screen lines
    72-79 (row 13, V scroll $1F) and 144-151 (row 15, V scroll -25)."""
    v = vl.load_hex(os.path.join(run, "vram_d400.txt"), 0x10000)
    m = [bytearray(256) for _ in range(224)]
    for row, top in ((13, 72), (15, 144)):
        for c in range(32):
            w = vl.word(v, 0x400 + row * 32 + c)
            t = w & 0x3FF
            if not t:
                continue
            for y in range(8):
                for x in range(8):
                    tx = 7 - x if w & 0x4000 else x
                    ty = 7 - y if w & 0x8000 else y
                    if vl.px2(v, t, tx, ty):
                        m[top + y][c * 8 + x] = 1
    return m


def analyse(run, rom, themes):
    name = os.path.basename(run.rstrip("/\\"))
    frs = [r for r in vf.parse_frames(os.path.join(run, "frames.txt")) if r["play"]]
    fields = {}
    hud = hud_mask(run)
    hud_px = sum(sum(r) for r in hud)
    tot = collections.Counter()
    frames_with = collections.Counter()
    p3_groups = collections.Counter()
    p3_tiles = collections.Counter()
    cells = collections.defaultdict(list)
    pals = collections.defaultdict(list)
    maxtile = 0
    prev = None
    n = 0
    for r in frs:
        if prev is None or r["d"] != prev["d"] + 1:
            prev = r
            continue
        if r["field"] not in fields:
            fields[r["field"]] = hi_mask(uf.Field(rom, r["field"], themes))
        hm = fields[r["field"]]
        cx, cy = prev["w0210"], prev["w0212"]
        sp = [s for s in vf.sprites(r["oam"]) if s["xvis"] and s["yvis"]]
        n += 1
        water = r["w0BB2"] - prev["w0212"]
        wave = None
        even = r["hdma"][0x0C:0x0E] != b"\x01\x13"
        if even and 8 <= water <= 224 and water >= 160:
            wave = (water - 8, water)
        fc = collections.Counter()
        cls_cells = {2: set(), 3: set()}
        cls_pals = {2: set(), 3: set()}
        for s in sp:
            maxtile = max(maxtile, s["tile"])
            for k in range(s["size"] // 8):
                for j in range(s["size"] // 8):
                    cls_cells[s["prio"]].add(s["tile"] + j + 16 * k)
            cls_pals[s["prio"]].add(s["pal"])
            if s["prio"] == 3:
                p3_groups[s["i"] // 8 * 8] += 1
                p3_tiles[s["tile"]] += 1
            for ky in range(s["size"]):
                yy = (s["y"] + ky) & 0xFF   # same line convention as tools/video_layers.py
                if yy >= 224:
                    continue
                for kx in range(s["size"]):
                    xx = (s["x"] + kx) & 0x1FF
                    if xx >= 256:
                        continue
                    if hm[(cy + yy) & 0x1FF][(cx + xx) & 0x1FF]:
                        fc["A" if s["prio"] == 2 else "B"] += 1
                    if hud[yy][xx]:
                        fc["C_hud"] += 1
                    if wave and wave[0] <= yy < wave[1]:
                        fc["C_wave"] += 1
        first = (r["w0236"] >> 1) & 0x7F
        order = sorted(sp, key=lambda s: (s["i"] - first) & 0x7F)
        for a in range(len(order)):
            for b in range(a + 1, len(order)):
                s, t = order[a], order[b]
                if s["prio"] == 2 and t["prio"] == 3:
                    ox = min(s["x"] + s["size"], t["x"] + t["size"]) - max(s["x"], t["x"])
                    oy = min(s["y"] + s["size"], t["y"] + t["size"]) - max(s["y"], t["y"])
                    if ox > 0 and oy > 0:
                        fc["D"] += ox * oy
        for k, v in fc.items():
            tot[k] += v
            frames_with[k] += 1
        for p in (2, 3):
            cells[p].append(len(cls_cells[p]))
            pals[p].append(len(cls_pals[p]))
        cells["all"].append(len(cls_cells[2] | cls_cells[3]))
        pals["all"].append(len(cls_pals[2] | cls_pals[3]))
        prev = r
    print("== %s: %d frames (fields %s), HUD opaque pixels %d" % (
        name, n, " ".join("%02X" % k for k in fields), hud_px))
    for k, label in (("A", "prio-2 sprite px under field-high px"), ("B", "prio-3 sprite px over field-high px"),
                     ("C_hud", "sprite px under HUD px"), ("C_wave", "sprite px in the wave row"),
                     ("D", "px of prio-2-in-front-of-prio-3 sprite overlaps")):
        print("  %-48s frames %5d (%.1f%%)  total px %d" % (label, frames_with[k], 100.0 * frames_with[k] / max(n, 1), tot[k]))
    print("  prio-3 sprites by OAM group %s" % dict(sorted(p3_groups.items())))
    print("  prio-3 tiles (top 12) %s" % ", ".join("$%03X:%d" % (t, c) for t, c in p3_tiles.most_common(12)))
    for p in (2, 3, "all"):
        print("  OBJ 8x8 cells in use, prio %s: max %d mean %.1f; palettes max %d" % (
            p, max(cells[p]), sum(cells[p]) / max(len(cells[p]), 1), max(pals[p])))
    print("  highest OBJ tile number used $%03X" % maxtile)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("runs", nargs="*")
    args = ap.parse_args()
    runs = args.runs or [os.path.join(TOP, "ref", "video", n) for n in ("natural", "demo0", "demo1")]
    rom = um_comp.Rom()
    themes = {}
    for r in runs:
        analyse(r, rom, themes)


if __name__ == "__main__":
    main()
