#!/usr/bin/env python3
# Umihara Kawase for the Casio Loopy
# Copyright (C) 2026 Derek Quenneville
# SPDX-License-Identifier: GPL-2.0-or-later
"""Render the SNES play screen layer by layer from a Mesen VRAM/CGRAM dump
and the per-frame log of mesen/video_frames.lua, for docs/video-design.md.

  video_layers.py RUNDIR D [--shot PNG] [--out DIR]

D is a playback frame with a dump (100, 400, 700). Reads RUNDIR/vram_dD.txt,
RUNDIR/cgram_dD.txt and the "F" line of frame d=D in RUNDIR/frames.txt.
Writes DIR/<run>_dD_<layer>.png for bg1lo, bg1hi, bg2, bg3, obj0-obj3 and
a composite in mode 1 priority order, and compares the composite with the
screenshot of that frame (default ../screenshots/video/<run>/dDDDDD.png).

What the renderer assumes, each from the ROM:
  mode 1, BG3 priority bit ($2105=$29, 80:8464); BG1 map VRAM word $4000,
  64x32 ($2107=$41), chr base 0; BG2 map word $3C00, 32x32 ($2108=$3C),
  chr base $4000 ($210B=$40), 16x16 characters ($2105 bit 5, see
  docs/gfx.md: Mesen's interpretation); BG3 map word $0400 32x32
  ($2109=$04), chr base 0 ($210C=0, 80:80C9), 2bpp;
  OBJ chr base 0, 8x8/16x16 ($2101=0);
  BG1 scroll = $0210, $0212 (80:83AE writes $0212-1 to $210E; SNES shows
  line y of the screen from map y = V+1+y... the +1 cancels);
  BG2 scroll per line from HDMA 80:E568; BG3 scroll per line from the HDMA
  table at $0B98 and BG3 enable per line from $0B80 (80:E501, 80:E65C);
  brightness: $2100=$0F at the NMI (80:83E8), $0BC0 from the V-IRQ line
  (80:8433) to the bottom.
"""
import argparse
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
TOP = os.path.normpath(os.path.join(HERE, "..", ".."))
sys.path.insert(0, HERE)
import um_comp  # noqa: E402
import video_frames as vf  # noqa: E402


def load_hex(path, size):
    mem = bytearray(size)
    for line in open(path, encoding="utf-8"):
        if line.startswith("#") or not line.strip():
            continue
        a, h = line.split()
        b = bytes.fromhex(h)
        mem[int(a, 16):int(a, 16) + len(b)] = b
    return mem


def rgb(c):
    r, g, b = c & 31, c >> 5 & 31, c >> 10 & 31
    return ((r << 3) | (r >> 2), (g << 3) | (g >> 2), (b << 3) | (b >> 2))


def px4(vram, t, x, y):
    """4bpp char t (32 bytes at byte 32*t), pixel (x, y)."""
    o = (t * 32) & 0xFFFF
    b = 7 - x
    return ((vram[(o + 2 * y) & 0xFFFF] >> b) & 1) | ((vram[(o + 2 * y + 1) & 0xFFFF] >> b) & 1) << 1 | \
        ((vram[(o + 16 + 2 * y) & 0xFFFF] >> b) & 1) << 2 | ((vram[(o + 16 + 2 * y + 1) & 0xFFFF] >> b) & 1) << 3


def px2(vram, t, x, y):
    """2bpp char t (16 bytes at byte 16*t), pixel (x, y)."""
    o = (t * 16) & 0xFFFF
    b = 7 - x
    return ((vram[(o + 2 * y) & 0xFFFF] >> b) & 1) | ((vram[(o + 2 * y + 1) & 0xFFFF] >> b) & 1) << 1


def word(vram, w):
    return vram[(2 * w) & 0xFFFF] | vram[(2 * w + 1) & 0xFFFF] << 8


def hdma_lines(table, stride, lines=224):
    """Non-repeat HDMA table (count, data...) -> per-line data (last value
    persists). Repeat entries (count >= $80) write every line."""
    out = []
    i = 0
    cur = None
    while len(out) < lines:
        c = table[i] if i < len(table) else 0
        if c == 0:
            break
        n = c & 0x7F if c & 0x80 else c
        if c & 0x80:
            for k in range(n):
                cur = table[i + 1 + k * stride:i + 1 + (k + 1) * stride]
                out.append(cur)
            i += 1 + n * stride
        else:
            cur = table[i + 1:i + 1 + stride]
            out.extend([cur] * n)
            i += 1 + stride
    while len(out) < lines:
        out.append(cur)
    return out[:lines]


def render(run, d, shot, outdir, state_d=None):
    """state_d: take OAM, scroll, HDMA tables and IRQ state from that logged
    frame instead of d (the VRAM/CGRAM dump stays d's) -- for matching a
    screenshot that shows an earlier frame than the one it was taken at."""
    from PIL import Image
    rom = um_comp.Rom()
    name = os.path.basename(run.rstrip("/\\"))
    vram = load_hex(os.path.join(run, "vram_d%d.txt" % d), 0x10000)
    cg = load_hex(os.path.join(run, "cgram_d%d.txt" % d), 0x200)
    col = [rgb(cg[2 * i] | cg[2 * i + 1] << 8) for i in range(256)]
    frs = [r for r in vf.parse_frames(os.path.join(run, "frames.txt")) if r["play"]]
    sd = d if state_d is None else state_d
    fr = [r for r in frs if r["d"] == sd][0]
    prev = [r for r in frs if r["d"] == sd - 1]
    W, H = 256, 224
    # BG1 scroll the frame was drawn with: the PPU registers when logged
    # (video_sync.lua), else the shadow $0210/$0212 of the previous frame
    # (the NMI 80:83AE uploads it after that frame's endFrame log).
    if "reg_h" in fr:
        sx, sy = fr["reg_h"], (fr["reg_v"] + 1) & 0x3FF
    elif prev:
        sx, sy = prev[0]["w0210"], prev[0]["w0212"]
    else:
        sx, sy = fr["w0210"], fr["w0212"]
    # layers: dict name -> 2D list of (colour index or None)
    L = {k: [[None] * W for _ in range(H)] for k in ("bg1lo", "bg1hi", "bg2", "bg3lo", "bg3hi")}
    O = {p: [[None] * W for _ in range(H)] for p in range(4)}
    # BG1: 64 columns x 32 rows, stored as 80:B1EB writes it: columns 0-31 of
    # ring row k (field row mod 32) at word $4000 + 32k, columns 32-63 at
    # $4400 + 32k (80:B20E-B244). Mesen displays exactly this (97.5% of
    # opaque BG1 pixels equal against a 64-words-a-row reading's 6%).
    for y in range(H):
        my = (sy + y) & 0xFF
        for x in range(W):
            mx = (sx + x) & 0x1FF
            c = mx >> 3
            w = word(vram, (0x4400 if c >= 32 else 0x4000) + (my >> 3) * 32 + (c & 31))
            tx, ty = mx & 7, my & 7
            if w & 0x4000:
                tx = 7 - tx
            if w & 0x8000:
                ty = 7 - ty
            p = px4(vram, w & 0x3FF, tx, ty)
            if p:
                L["bg1hi" if w & 0x2000 else "bg1lo"][y][x] = (w >> 10 & 7) * 16 + p
    # BG2: HDMA ch.5 from ROM 80:E568, 4 bytes H lo, H hi, V lo, V hi
    t5 = rom.bytes(0x80E568, 0x40)
    b2 = hdma_lines(t5, 4)
    for y in range(H):
        e = b2[y]
        h2 = (e[0] | e[1] << 8) & 0x3FF
        v2 = (e[2] | e[3] << 8) & 0x3FF
        my = (v2 + 1 + y) & 0x1FF
        for x in range(W):
            mx = (h2 + x) & 0x1FF
            w = word(vram, 0x3C00 + (my >> 4) * 32 + (mx >> 4))
            tx, ty = mx & 15, my & 15
            if w & 0x4000:
                tx = 15 - tx
            if w & 0x8000:
                ty = 15 - ty
            t = (w & 0x3FF) + (tx >> 3) + 16 * (ty >> 3)
            p = px4(vram, 0x400 + t, tx & 7, ty & 7)   # chr base word $4000 = 4bpp tile $400
            if p:
                L["bg2"][y][x] = (w >> 10 & 7) * 16 + p
    # BG3: enable per line from the $212C table at $0B80, scroll from $0B98
    hd = fr["hdma"]
    en = hdma_lines(hd[0:0x18], 1)
    s3 = hdma_lines(hd[0x18:0x2E], 4)
    for y in range(H):
        if not (en[y] and en[y][0] & 4):
            continue
        e = s3[y]
        h3 = (e[0] | e[1] << 8) & 0x3FF
        v3 = (e[2] | e[3] << 8) & 0x3FF
        my = (v3 + 1 + y) & 0xFF
        for x in range(W):
            mx = (h3 + x) & 0xFF
            w = word(vram, 0x0400 + (my >> 3) * 32 + (mx >> 3))
            tx, ty = mx & 7, my & 7
            if w & 0x4000:
                tx = 7 - tx
            if w & 0x8000:
                ty = 7 - ty
            p = px2(vram, w & 0x3FF, tx, ty)
            if p:
                L["bg3hi" if w & 0x2000 else "bg3lo"][y][x] = (w >> 10 & 7) * 4 + p
    # OBJ, lower index in front
    for s in reversed(vf.sprites(fr["oam"])):
        if not (s["xvis"] and s["yvis"]):
            continue
        n = s["size"]
        for ky in range(n):
            # picture row 0 is the first displayed line: BG rows use V+1+y,
            # sprites their OAM Y as is
            yy = (s["y"] + ky) & 0xFF
            if yy >= H:
                continue
            for kx in range(n):
                xx = (s["x"] + kx) & 0x1FF
                if xx >= W:
                    continue
                tx = n - 1 - kx if s["flip"] & 1 else kx
                ty = n - 1 - ky if s["flip"] & 2 else ky
                t = s["tile"] + (tx >> 3) + 16 * (ty >> 3)
                p = px4(vram, t, tx & 7, ty & 7)
                if p:
                    O[s["prio"]][yy][xx] = 0x80 + s["pal"] * 16 + p
    # mode 1 with the BG3 priority bit, front to back
    order = [L["bg3hi"], O[3], L["bg1hi"], O[2], L["bg1lo"], L["bg2"], O[1], L["bg3lo"], O[0]]
    irq = fr["vtimer"] if fr["vtimer"] < 224 else 999
    os.makedirs(outdir, exist_ok=True)

    def save(grid, fname, bright_by_line=False):
        im = Image.new("RGB", (W, H))
        pp = im.load()
        for y in range(H):
            for x in range(W):
                v = grid[y][x]
                c = col[v] if v is not None else (col[0] if bright_by_line else (0, 0, 0))
                if bright_by_line:
                    br = 15 if y < irq else fr["w0BC0"]
                    c = tuple(k * br // 15 for k in c)
                pp[x, y] = c
        im.save(os.path.join(outdir, fname))
        return im

    for k, g in list(L.items()) + [("obj%d" % p, O[p]) for p in range(4)]:
        save(g, "%s_d%d_%s.png" % (name, d, k))
    names = ["bg3hi", "obj3", "bg1hi", "obj2", "bg1lo", "bg2", "obj1", "bg3lo", "obj0"]
    comp = [[None] * W for _ in range(H)]
    src = [[None] * W for _ in range(H)]
    for y in range(H):
        for x in range(W):
            for k, g in enumerate(order):
                if g[y][x] is not None:
                    comp[y][x] = g[y][x]
                    src[y][x] = names[k]
                    break
    im = save(comp, "%s_d%d_composite.png" % (name, d), bright_by_line=True)
    if shot and os.path.exists(shot):
        ref = Image.open(shot).convert("RGB")
        a, b = im.load(), ref.load()
        same = sum(1 for y in range(H) for x in range(W) if a[x, y] == b[x, y])
        diff_rows = [y for y in range(H) if any(a[x, y] != b[x, y] for x in range(W))]
        print("%s d=%d: composite vs screenshot %d/%d pixels equal (%.2f%%); rows with differences: %d (first %s)" % (
            name, d, same, W * H, 100.0 * same / (W * H), len(diff_rows), diff_rows[:10]))
        by = {}
        for y in range(H):
            for x in range(W):
                k = src[y][x] or "backdrop"
                t = by.setdefault(k, [0, 0])
                t[1] += 1
                t[0] += a[x, y] == b[x, y]
        print("  equal by source layer: %s" % ", ".join("%s %d/%d" % (k, v[0], v[1]) for k, v in sorted(by.items())))
    counts = {k: sum(1 for row in g for v in row if v is not None) for k, g in L.items()}
    counts.update({"obj%d" % p: sum(1 for row in O[p] for v in row if v is not None) for p in range(4)})
    print("  opaque pixels per layer: %s; IRQ line %d, below-line brightness %d" % (counts, fr["vtimer"], fr["w0BC0"]))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("run")
    ap.add_argument("d", type=int)
    ap.add_argument("--shot")
    ap.add_argument("--out", default=os.path.join(TOP, "screenshots", "video", "layers"))
    ap.add_argument("--state", type=int, help="frame d whose logged state to render with d's VRAM")
    args = ap.parse_args()
    name = os.path.basename(args.run.rstrip("/\\"))
    shot = args.shot or os.path.join(TOP, "screenshots", "video", name, "d%05d.png" % args.d)
    render(args.run, args.d, shot, args.out, args.state)


if __name__ == "__main__":
    main()
