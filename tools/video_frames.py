#!/usr/bin/env python3
# Umihara Kawase for the Casio Loopy
# Copyright (C) 2026 Derek Quenneville
# SPDX-License-Identifier: GPL-2.0-or-later
"""Summarise mesen/video_frames.lua logs for docs/video-design.md.

  video_frames.py [RUNDIR ...] [--csv FILE]

RUNDIR defaults to ../ref/video/{natural,demo0,demo1}. For the playback
frames of each run (WRAM $0204 bit 8, 80:8AEB) it reports:

OBJ (SNES OAM, 4 bytes an entry + the 32-byte high table; $2101 = 0 from
80:8464, so small = 8x8 and large = 16x16):
  - sprites on screen, sizes, priorities (attr bits 4-5), palettes (bits 1-3);
  - sprite pixels per scanline, counted the way the Loopy's fetch budget is
    (docs/loopy-vdp.md): the widths of every sprite whose Y range covers the
    line, (a) counting only sprites that are on screen in X too (what a port
    that parks X-offscreen sprites would spend) and (b) counting every
    sprite whose Y range is on screen;
  - the SNES's own per-line limits (32 sprites / 34 8x8 tiles).
Uploads: VRAM bytes per frame from the NMI request words (80:81C6-837B,
80:83EC queue) and from the write callbacks, CGRAM bytes.
Water: brightness at the end of the frame, V-IRQ line, main-screen layers.
"""
import argparse
import collections
import os
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
TOP = os.path.normpath(os.path.join(HERE, "..", ".."))


def parse_frames(path):
    out = []
    for line in open(path, encoding="utf-8"):
        if not line.startswith("F "):
            continue
        p = line.split()
        r = {
            "frame": int(p[1]), "play": p[2] == "1", "d": int(p[3]),
            "w0202": int(p[4], 16), "w0204": int(p[5], 16), "field": int(p[6], 16),
            "w0210": int(p[7], 16), "w0212": int(p[8], 16), "w0BB2": int(p[9], 16),
            "w0BC0": int(p[10], 16), "w021E": int(p[11], 16), "w0236": int(p[12], 16),
            "w0220": int(p[13], 16), "w0222": int(p[14], 16),
            "bright": int(p[15]), "main": int(p[16]), "sub": int(p[17]), "vtimer": int(p[18]),
            "oambase": int(p[19]), "oamprio": p[20], "vw": int(p[21]), "cw": int(p[22]),
            "hdma": bytes.fromhex(p[23]), "oam": bytes.fromhex(p[24]),
        }
        if len(p) >= 27:   # mesen/video_sync.lua: PPU BG1 scroll registers
            r["reg_h"], r["reg_v"] = int(p[25]), int(p[26])
        out.append(r)
    return out


def parse_nmi(path):
    """frame -> dict of upload byte counts by kind (80:81C6-83AB)."""
    out = {}
    rx = re.compile(r"N (\d+) q=(\d+) \[(.*?)\] 226=(\w+) 228=(\w+) 22A=(\w+) 22C=(\w+) 220=(\w+) 222=(\w+) 201=(\w+) 238=(\w+) 23A=(\w+)")
    for line in open(path, encoding="utf-8"):
        m = rx.match(line)
        if not m:
            continue
        fr = int(m.group(1))
        k = collections.Counter()
        for e in m.group(3).split():
            size, addr, src = e.split(":")
            size, addr = int(size, 16), int(addr, 16)
            k["queue"] += size
            if 0x4000 <= addr < 0x4800:
                k["q_bg1map"] += size
            elif addr < 0x0400:
                k["q_lowchr"] += size
            elif addr < 0x0800:
                k["q_bg3map"] += size
            else:
                k["q_other"] += size
            k["q_entries"] += 1
        w226, w228, w22A, w22C, w220, w222, w201, w238, w23A = [int(m.group(i), 16) for i in range(4, 13)]
        if not w226 & 0x8000:
            k["obj226"] += 4 * 0x60        # 80:81EC-8247
        if not w228 & 0x8000:
            k["obj228"] += 2 * 0x40        # 80:824A-827D
        if not w22A & 0x8000:
            k["obj22A"] += 2 * 0x40        # 80:8280-82B3
        if not w22C & 0x8000:
            k["obj22C"] += 0x20            # 80:82B6-82DD
        if w220:                           # 80:82E0-833D: 4x16 bytes a step
            a, n = 0x40, 0
            while True:
                n += 1
                a = (a + 0x20) & 0xFFFF
                if not a < w220:
                    break
            if w222:
                a2 = 0x240
                while True:
                    n += 1
                    a2 = (a2 + 0x20) & 0xFFFF
                    if not a2 < w222:
                        break
            k["line220"] += 64 * n
        if w201 & 0x10:
            k["b4"] += 32                  # 80:8340-837B
        if not w238 & 0x8000:
            k["cgram"] += 2 * (w23A & 0xFFFF)
        k["vram_total"] = sum(v for kk, v in k.items() if kk in (
            "queue", "obj226", "obj228", "obj22A", "obj22C", "line220", "b4"))
        out[fr] = k
    return out


def sprites(oam):
    """Decoded on-screen SNES sprites: (index, x, y, size, prio, pal, tile)."""
    res = []
    for i in range(128):
        x, y, t, a = oam[4 * i:4 * i + 4]
        hi = oam[0x200 + i // 4] >> (2 * (i % 4))
        x |= (hi & 1) << 8
        size = 16 if hi & 2 else 8
        if x >= 256 and x + size <= 512:
            xvis = False
        else:
            xvis = True
        rows = [(y + k) & 0xFF for k in range(size)]
        yvis = any(r < 224 for r in rows)
        res.append({"i": i, "x": x, "y": y, "size": size, "prio": a >> 4 & 3, "pal": a >> 1 & 7,
                    "tile": t | (a & 1) << 8, "flip": a >> 6, "xvis": xvis, "yvis": yvis, "rows": rows})
    return res


def line_budget(sp):
    px_x = [0] * 224
    px_y = [0] * 224
    cnt = [0] * 224
    tiles = [0] * 224
    for s in sp:
        if not s["yvis"]:
            continue
        for r in s["rows"]:
            if r >= 224:
                continue
            px_y[r] += s["size"]
            if s["xvis"]:
                px_x[r] += s["size"]
                cnt[r] += 1
                tiles[r] += s["size"] // 8
    return px_x, px_y, cnt, tiles


def pct(vals, q):
    v = sorted(vals)
    return v[min(len(v) - 1, int(q * (len(v) - 1)))]


def summarise(run, csv):
    fr = parse_frames(os.path.join(run, "frames.txt"))
    nmi = parse_nmi(os.path.join(run, "nmi.txt"))
    name = os.path.basename(run.rstrip("/\\"))
    play = [r for r in fr if r["play"]]
    print("== %s: %d frames logged, %d playback frames (field %s)" % (
        name, len(fr), len(play), sorted(set("%02X" % r["field"] for r in play))))
    if not play:
        return {}
    stats = collections.defaultdict(list)
    prios = collections.Counter()
    pals_frame = collections.Counter()
    sizes = collections.Counter()
    worst = (0, None, None)
    worst_y = (0, None, None)
    over128 = 0
    over128_y = 0
    lines_over = collections.Counter()
    snes_over = 0
    idx_prio = collections.defaultdict(collections.Counter)
    bright = collections.Counter()
    mains = collections.Counter()
    vt = collections.Counter()
    oambase = collections.Counter()
    for r in play:
        sp = sprites(r["oam"])
        vis = [s for s in sp if s["xvis"] and s["yvis"]]
        stats["visible"].append(len(vis))
        for s in vis:
            prios[s["prio"]] += 1
            sizes[s["size"]] += 1
            idx_prio[s["i"] // 8 * 8][s["prio"]] += 1
        pals_frame[len(set(s["pal"] for s in vis))] += 1
        px_x, px_y, cnt, tiles = line_budget(sp)
        mx, my = max(px_x), max(px_y)
        stats["maxpx_x"].append(mx)
        stats["maxpx_y"].append(my)
        stats["lines_over128_x"].append(sum(1 for v in px_x if v > 128))
        if mx > worst[0]:
            worst = (mx, r["d"], px_x.index(mx))
        if my > worst_y[0]:
            worst_y = (my, r["d"], px_y.index(my))
        over128 += mx > 128
        over128_y += my > 128
        for v in px_x:
            if v > 128:
                lines_over[(v - 1) // 16 * 16 + 16] += 1
        if max(cnt) > 32 or max(tiles) > 34:
            snes_over += 1
        bright[r["bright"]] += 1
        mains[r["main"]] += 1
        vt[r["vtimer"]] += 1
        oambase[r["oambase"]] += 1
        k = nmi.get(r["frame"], collections.Counter())
        stats["vram_nmi"].append(k.get("vram_total", 0))
        stats["vw"].append(r["vw"])
        stats["cg"].append(k.get("cgram", 0))
        stats["cw"].append(r["cw"])
        stats["dots"].append(r["w021E"] if r["w021E"] != 0xFFFF else 0)
        for kk in ("queue", "q_bg1map", "q_lowchr", "q_bg3map", "q_other", "obj226", "obj228", "obj22A", "obj22C", "line220", "b4"):
            stats[kk].append(k.get(kk, 0))
        if csv is not None:
            csv.write("%s,%d,%d,%d,%d,%d,%d,%d,%d,%d\n" % (name, r["frame"], r["d"], len(vis), mx, my,
                                                          k.get("vram_total", 0), r["vw"], r["cw"], r["bright"]))
    n = len(play)

    def row(label, key):
        v = stats[key]
        print("  %-26s mean %7.1f  p50 %5d  p95 %5d  p99 %5d  max %5d" % (
            label, sum(v) / n, pct(v, .5), pct(v, .95), pct(v, .99), max(v)))

    row("sprites on screen", "visible")
    row("max sprite px/line (X-vis)", "maxpx_x")
    row("max sprite px/line (Y only)", "maxpx_y")
    row("lines >128 px (X-vis)", "lines_over128_x")
    print("  frames with a line >128 px: %d/%d (X-vis), %d/%d (Y only); worst %s (d, line) X-vis, %s Y only" % (
        over128, n, over128_y, n, worst, worst_y))
    print("  over-budget lines by px bucket: %s" % dict(sorted(lines_over.items())))
    print("  frames past the SNES 32-sprite/34-tile line limits: %d" % snes_over)
    print("  sizes %s; priorities (sprite-frames) %s; distinct OBJ palettes per frame %s" % (
        dict(sizes), dict(sorted(prios.items())), dict(sorted(pals_frame.items()))))
    print("  priority by OAM index group: %s" % {k: dict(v) for k, v in sorted(idx_prio.items())})
    row("VRAM bytes (NMI requests)", "vram_nmi")
    row("VRAM bytes ($2118/9 writes)", "vw")
    for kk in ("queue", "q_bg1map", "q_lowchr", "q_bg3map", "q_other", "obj226", "obj228", "obj22A", "obj22C", "line220", "b4"):
        row("  of which " + kk, kk)
    row("CGRAM bytes (requests)", "cg")
    row("CGRAM bytes ($2122 writes)", "cw")
    row("line dots $021E", "dots")
    print("  brightness at end of frame %s; main screen %s; V-IRQ line %s" % (
        dict(bright), dict(mains), dict(sorted(vt.items())[:12])))
    print("  OAM base (priority rotation) values: %d distinct, e.g. %s" % (len(oambase), dict(oambase.most_common(6))))
    return stats


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("runs", nargs="*")
    ap.add_argument("--csv")
    args = ap.parse_args()
    runs = args.runs or [os.path.join(TOP, "ref", "video", n) for n in ("natural", "demo0", "demo1")]
    csv = open(args.csv, "w", encoding="utf-8", newline="\n") if args.csv else None
    if csv:
        csv.write("run,frame,d,sprites,maxpx_x,maxpx_y,vram_nmi,vram_writes,cgram_writes,bright\n")
    for r in runs:
        summarise(r, csv)
    if csv:
        csv.close()


if __name__ == "__main__":
    main()
