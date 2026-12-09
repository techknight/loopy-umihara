#!/usr/bin/env python3
# Umihara Kawase for the Casio Loopy
# Copyright (C) 2026 Derek Quenneville
# SPDX-License-Identifier: GPL-2.0-or-later
"""Field (level) records, maps, tiles and palettes of the original
(docs/fields.md, docs/gfx.md). Everything is decoded from the ROM; Mesen
dumps are only used by --verify.

  um_fields.py [--out DIR] [--report FILE] [--field XX]
      parse the 64 pointers / 49 records at 81:F218, decode every field
      (80:AF87) and write
        DIR/field_XX.png     BG1 64x64 tiles (512x512), backdrop colour 0
        DIR/cells_XX.png     the 64x64 cell map ($7E:4100), 8x8 per cell
        DIR/bg2_theme_T.png  the BG2 picture of each theme (80:E3AB)
      and a text report (default DIR/fields_report.txt).
      DIR defaults to ../screenshots/fields beside the repository. Output is
      ROM-derived and must stay outside the repository.
  um_fields.py --verify REFDIR --shots SHOTDIR
      compare with mesen/comp_probe.lua dumps: WRAM $2000-$57FF, VRAM tiles,
      CGRAM, and each screenshot's BG1 pixels at the logged scroll.
"""
import argparse
import collections
import glob
import hashlib
import os
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
TOP = os.path.normpath(os.path.join(HERE, "..", ".."))
sys.path.insert(0, HERE)
import um_comp  # noqa: E402

FIELD_PTRS = 0x81F218      # 80:9093: ADC $81F218,X (64 words, bank $81)
THEME_STREAMS = 0x80AE80   # 80:AFE4-B00F: 8 bytes per theme (ptr A, ptr B)
BG2_CHR_PTRS = 0x80E45B    # 80:E3F3-E3FB: 4 bytes per theme
BG2_PAL = 0x80E47A         # 80:E3C1-E3CA: 16 colours -> CGRAM 0-15
HDMA_BG2_SCROLL = 0x80E568  # 80:E52D: HDMA ch.5 table, mode 3 -> $210F/$2110
TILE_BASE = 0x3F2          # 80:AFB6: first tile = $03F2 - word $5400


def rd24(rom, a):
    return rom.byte(a) | rom.byte(a + 1) << 8 | rom.byte(a + 2) << 16


def rd16(rom, a):
    return rom.byte(a) | rom.byte(a + 1) << 8


class Theme:
    """Streams A (15 palettes + 1024 tiles) and B (1024 tiles), 80:AFD5."""

    def __init__(self, rom, t):
        self.index = t
        e = THEME_STREAMS + 8 * t
        self.ptr_a = rd24(rom, e)
        self.ptr_b = rd24(rom, e + 3)
        a, _ = um_comp.decompress(rom, self.ptr_a)
        self.pal15 = a[:0x1E0]            # 80:AFF8: $86 = $1E0 -> $7E:5600
        chunks = a[0x1E0:]                 # 80:AF22-AF2A: $100-byte chunks at $5502
        if self.ptr_b & 0xFFFF:            # 80:B005-B008
            b, _ = um_comp.decompress(rom, self.ptr_b)
            chunks += b
        self.chunks = chunks

    def palette(self, v):
        """16 BGR555 colours of selector v (80:AEEE-AF04: source
        ((v << 5) & $1E0) + $55E0, i.e. palette v-1 of the 15)."""
        off = ((v << 5) & 0x1E0) - 0x20
        if off < 0:
            return None  # would copy $7E:55E0-55FF (not stream data)
        return [self.pal15[off + 2 * i] | self.pal15[off + 2 * i + 1] << 8 for i in range(16)]


class Field:
    def __init__(self, rom, fid, themes):
        self.id = fid
        self.rec_addr = 0x810000 | rd16(rom, FIELD_PTRS + 2 * fid)
        self.rec = rom.bytes(self.rec_addr, 0x25)
        self.ptr = rd24(rom, self.rec_addr)          # 80:AF92-AF9C
        self.theme_index = self.rec[3] & 7           # 80:AFD8-AFDC
        if self.theme_index not in themes:
            themes[self.theme_index] = Theme(rom, self.theme_index)
        self.theme = themes[self.theme_index]
        data, self.clen = um_comp.decompress(rom, self.ptr)
        self.raw = data
        self.cells = data[0x0000:0x1000]             # -> $7E:4100 (80:AFAD)
        tm = data[0x1000:0x3000]                     # -> $7E:2000 (80:AEBE)
        tail = data[0x3000:0x3108]                   # -> $7E:5400 (80:AED3)
        self.count = tail[0] | tail[1] << 8
        self.first = (TILE_BASE - self.count) & 0xFFFF   # $022E, 80:AFB6-AFBE
        self.mask = tail[2:0x102]                    # $5402+k, 80:AF3C
        self.sel = tail[0x102:0x108]                 # $5502-$5507, 80:AEEE
        # 80:AFC3-AFD3: every word += $022E (16-bit)
        self.words = [((tm[2 * i] | tm[2 * i + 1] << 8) + self.first) & 0xFFFF
                      for i in range(0x1000)]
        # tiles: chunk k of the theme's tile data, block j, if mask bit j
        # (LSB first) of byte k is set, uploaded to the next tile number
        # starting at $022E (80:AF38-AF7B)
        self.tiles = {}
        t = self.first
        for k in range(256):
            m = self.mask[k]
            for j in range(8):
                if m >> j & 1:
                    off = k * 256 + j * 32
                    self.tiles[t] = bytes(self.theme.chunks[off:off + 32])
                    t += 1
        self.last = t  # one past the last tile uploaded
        # CGRAM: colours 0-15 from 80:E47A (80:E3C1), palettes 2-7 from the
        # selectors (80:AEEB: Y = $5240 = colour $20)
        self.cgram = {}
        for i in range(16):
            self.cgram[i] = rd16(rom, BG2_PAL + 2 * i)
        for i, v in enumerate(self.sel):
            p = self.theme.palette(v)
            for c in range(16):
                self.cgram[0x20 + 16 * i + c] = None if p is None else p[c]

    def tile_pixels(self, tn):
        return self.tiles.get(tn)

    @property
    def music(self):
        return self.rec[5]


def planar4(d, x, y):
    """SNES 4bpp planar tile: 32 bytes, rows of (plane0, plane1) then rows of
    (plane2, plane3); bit 7 = leftmost pixel."""
    b = 7 - x
    return ((d[2 * y] >> b) & 1) | ((d[2 * y + 1] >> b) & 1) << 1 | \
        ((d[16 + 2 * y] >> b) & 1) << 2 | ((d[16 + 2 * y + 1] >> b) & 1) << 3


def rgb(c):
    if c is None:
        return (255, 0, 255)
    r, g, b = c & 31, c >> 5 & 31, c >> 10 & 31
    return ((r << 3) | (r >> 2), (g << 3) | (g >> 2), (b << 3) | (b >> 2))


def tile_block(pix, w):
    """8x8 colour-index block (None = transparent) of tilemap word w."""
    hf, vf = w >> 14 & 1, w >> 15 & 1
    pal = w >> 10 & 7
    out = []
    for y in range(8):
        row = []
        for x in range(8):
            sx = 7 - x if hf else x
            sy = 7 - y if vf else y
            p = planar4(pix, sx, sy)
            row.append(pal * 16 + p if p else None)
        out.append(row)
    return out


def render_bg1(f):
    """64x64-tile BG1 as a 512x512 grid of CGRAM indices (None = clear)."""
    grid = [[None] * 512 for _ in range(512)]
    missing = set()
    for r in range(64):
        for c in range(64):
            w = f.words[r * 64 + c]
            pix = f.tile_pixels(w & 0x3FF)
            if pix is None:
                missing.add(w & 0x3FF)
                continue
            blk = tile_block(pix, w)
            for y in range(8):
                gy = grid[r * 8 + y]
                for x in range(8):
                    gy[c * 8 + x] = blk[y][x]
    return grid, missing


def flips(d):
    """The four flip variants of a 32-byte tile, as pixel tuples."""
    px = [[planar4(d, x, y) for x in range(8)] for y in range(8)]
    v = []
    for hf in (0, 1):
        for vf in (0, 1):
            v.append(tuple(px[7 - y if vf else y][7 - x if hf else x]
                           for y in range(8) for x in range(8)))
    return v


def field_stats(f):
    tnums = collections.Counter(w & 0x3FF for w in f.words)
    pals = collections.Counter(w >> 10 & 7 for w in f.words)
    pats = set()
    canon = set()
    patpal = set()
    empty_tiles = set()
    for w in f.words:
        d = f.tile_pixels(w & 0x3FF)
        if d is None:
            continue
        v = flips(d)
        pats.add(v[0])
        canon.add(min(v))
        patpal.add((min(v), w >> 10 & 7))
        if not any(v[0]):
            empty_tiles.add(w & 0x3FF)
    # extent of non-transparent tiles
    rows = [r for r in range(64) if any((f.words[r * 64 + c] & 0x3FF) not in empty_tiles
                                       for c in range(64))]
    cols = [c for c in range(64) if any((f.words[r * 64 + c] & 0x3FF) not in empty_tiles
                                       for r in range(64))]
    pal_nonempty = collections.Counter((w >> 10 & 7) for w in f.words
                                       if (w & 0x3FF) not in empty_tiles)
    return {
        "tile_numbers": len(tnums),
        "patterns": len(pats),
        "patterns_flip": len(canon),
        "pattern_palette": len(patpal),
        "palettes_all": sorted(pals),
        "palettes_visible": sorted(pal_nonempty),
        "empty_tiles": sorted(empty_tiles),
        "extent": (min(rows), max(rows), min(cols), max(cols)) if rows else None,
        "prio": collections.Counter(w >> 13 & 1 for w in f.words),
        "flip": collections.Counter(w >> 14 for w in f.words),
        "cells_low3": collections.Counter(b & 7 for b in f.cells),
        "cells_hi5": collections.Counter(b >> 3 for b in f.cells),
    }


def bg2_picture(rom, theme):
    """BG2 picture of a theme (80:E3AB-E459): $3800 words of 4bpp chr from
    the 24-bit pointer at 80:E45B+4*theme uploaded to VRAM word $4800 (BG2
    tile $80 with BG2 chr base $4000, 80:8464 $210B=$40); map rows written
    at BG2 map word $3F20 (row 25 of the 32x32 map at $3C00): 7 rows of 32
    entries. Row r starts at A = $80 + $20*r; 8 entries A, A+2, ..., then
    8 more from A+$1C0, from A+$E0, from A+$2A0 (80:E40D-E458). Entries step
    by 2 and $2105 bit 5 is set (80:8464), i.e. 16x16 BG2 characters; the
    2x2 composition (t, t+1 / t+16, t+17) is the emulator's (Mesen)
    interpretation, checked by --verify, not something the code states."""
    ptr = rd24(rom, BG2_CHR_PTRS + 4 * theme)
    chr_ = rom.bytes(ptr, 0x7000)
    ents = []
    for r in range(7):
        a = 0x80 + 0x20 * r
        row = []
        for base in (0, 0x1C0, 0xE0, 0x2A0):
            for k in range(8):
                row.append((a + base + 2 * k) & 0xFFFF)
        ents.append(row)
    return ptr, chr_, ents


def bg2_grid(rom, theme):
    ptr, chr_, ents = bg2_picture(rom, theme)
    grid = [[None] * 512 for _ in range(112)]
    for r in range(7):
        for c in range(32):
            e = ents[r][c]
            t = e & 0x3FF
            for (dx, dy, k) in ((0, 0, 0), (8, 0, 1), (0, 8, 16), (8, 8, 17)):
                tn = t + k - 0x80
                d = chr_[tn * 32:tn * 32 + 32]
                if len(d) < 32:
                    continue
                for y in range(8):
                    for x in range(8):
                        p = planar4(d, x, y)
                        grid[r * 16 + dy + y][c * 16 + dx + x] = p if p else None
    return ptr, grid


def save_png(path, grid, cg, backdrop=0):
    from PIL import Image
    h = len(grid)
    w = len(grid[0])
    im = Image.new("RGB", (w, h))
    px = im.load()
    bd = rgb(cg.get(backdrop))
    cache = {}
    for y in range(h):
        row = grid[y]
        for x in range(w):
            v = row[x]
            if v is None:
                px[x, y] = bd
            else:
                if v not in cache:
                    cache[v] = rgb(cg.get(v))
                px[x, y] = cache[v]
    im.save(path)


def save_cells(path, f):
    from PIL import Image
    im = Image.new("RGB", (512, 512))
    px = im.load()
    cols = [(0, 0, 0), (255, 80, 80), (80, 255, 80), (80, 80, 255),
            (255, 255, 0), (255, 0, 255), (0, 255, 255), (255, 255, 255)]
    for r in range(64):
        for c in range(64):
            b = f.cells[r * 64 + c]
            lo, hi = b & 7, b >> 3
            base = (hi * 8 % 256, hi * 8 % 256, hi * 8 % 256)
            for y in range(8):
                for x in range(8):
                    edge = x in (0, 7) or y in (0, 7)
                    px[c * 8 + x, r * 8 + y] = cols[lo] if (lo and edge) else base
    im.save(path)


def distinct_ids(rom):
    seen = {}
    for i in range(64):
        p = rd16(rom, FIELD_PTRS + 2 * i)
        seen.setdefault(p, []).append(i)
    return seen


def report(rom, out, only=None):
    os.makedirs(out, exist_ok=True)
    themes = {}
    groups = distinct_ids(rom)
    lines = []
    L = lines.append
    L("# Field report (tools/um_fields.py). ROM-derived: keep outside the repository.")
    L("# BG1 field map: 64x64 8x8 tiles (512x512 px) per field (80:B1EB reads $7E:2000 as rows of 64 words).")
    L("")
    summary = []
    for p in sorted(groups, key=lambda p: groups[p][0]):
        ids = groups[p]
        fid = ids[0]
        if only is not None and fid != only:
            continue
        f = Field(rom, fid, themes)
        s = field_stats(f)
        rec = f.rec
        L("field %s  record %02X:%04X" % (" ".join("%02X" % i for i in ids), f.rec_addr >> 16, f.rec_addr & 0xFFFF))
        L("  record  " + " ".join("%02X" % b for b in rec))
        L("  stream %02X:%04X (%d bytes -> 12552)  theme %d (A %02X:%04X, B %02X:%04X)" % (
            f.ptr >> 16, f.ptr & 0xFFFF, f.clen, f.theme_index, f.theme.ptr_a >> 16,
            f.theme.ptr_a & 0xFFFF, f.theme.ptr_b >> 16, f.theme.ptr_b & 0xFFFF))
        L("  byte4 %02X  music %02X  water word $1B %04X  byte $1D %02X  byte $1E %02X  time $1F-$20 %X:%02X  exits %s" % (
            rec[4], rec[5], rec[0x1B] | rec[0x1C] << 8, rec[0x1D], rec[0x1E], rec[0x20], rec[0x1F],
            " ".join("%02X" % b for b in rec[0x21:0x25])))
        L("  tiles: %d uploaded from $%03X to $%03X (mask bits %d); tile words reference %d numbers, "
          "%d distinct 8x8 patterns, %d up to flips, %d (pattern,palette) pairs" % (
              f.count, f.first, f.last - 1, sum(bin(m).count("1") for m in f.mask),
              s["tile_numbers"], s["patterns"], s["patterns_flip"], s["pattern_palette"]))
        L("  palette selectors $5502-07: %s -> BG palettes 2-7; palettes in tile words: %s; on non-empty tiles: %s" % (
            " ".join("%X" % v for v in f.sel), s["palettes_all"], s["palettes_visible"]))
        L("  extent of non-empty tiles: rows %d-%d, cols %d-%d; priority bit %s; flip bits (V<<1|H) %s" % (
            s["extent"] + (dict(s["prio"]), dict(sorted(s["flip"].items())))))
        L("  cells low 3 bits: %s" % dict(sorted(s["cells_low3"].items())))
        L("  cells high 5 bits: %s" % dict(sorted(s["cells_hi5"].items())))
        missing_sel = [i for i, v in enumerate(f.sel) if f.theme.palette(v) is None]
        grid, missing = render_bg1(f)
        if missing or missing_sel:
            L("  WARNING: tiles not in the upload %s; selectors with no palette %s" % (sorted(missing), missing_sel))
        save_png(os.path.join(out, "field_%02X.png" % fid), grid, f.cgram)
        save_cells(os.path.join(out, "cells_%02X.png" % fid), f)
        L("")
        summary.append((ids, f, s))
    if only is None:
        L("# BG2 pictures (80:E3AB), per theme")
        for t in sorted(themes):
            ptr, grid = bg2_grid(rom, t)
            cg = {i: rd16(rom, BG2_PAL + 2 * i) for i in range(16)}
            save_png(os.path.join(out, "bg2_theme_%d.png" % t), grid, cg)
            _, chr_, _ = bg2_picture(rom, t)
            pats = set()
            canon = set()
            for k in range(0x380):
                d = chr_[k * 32:k * 32 + 32]
                v = flips(d)
                pats.add(v[0])
                canon.add(min(v))
            L("theme %d: chr %02X:%04X ($7000 bytes, 896 tiles, %d distinct patterns, %d up to flips), palette 0 only, 512x112 px" % (
                t, ptr >> 16, ptr & 0xFFFF, len(pats), len(canon)))
        L("")
        L("# Summary")
        L("fields: %d distinct records for 64 ids" % len(summary))
        mx = max(summary, key=lambda z: z[2]["patterns_flip"])
        L("BG1 map: every field is 64x64 tiles -> fits a 64x64-cell Loopy BG map exactly")
        L("BG1 distinct 8x8 patterns per field: max %d (field %02X), up to flips max %d; tile uploads max %d" % (
            max(z[2]["patterns"] for z in summary), mx[1].id, mx[2]["patterns_flip"],
            max(z[1].count for z in summary)))
        L("BG1 palettes used on non-empty tiles per field: max %d; union of CGRAM palettes %s" % (
            max(len(z[2]["palettes_visible"]) for z in summary),
            sorted(set(p for z in summary for p in z[2]["palettes_visible"]))))
        L("BG1 priority bit set in %d of %d fields" % (sum(1 for z in summary if z[2]["prio"].get(1)), len(summary)))
    path = os.path.join(out, "fields_report.txt")
    with open(path, "w", encoding="utf-8", newline="\n") as fh:
        fh.write("\n".join(lines) + "\n")
    print("\n".join(lines))
    print("wrote", path)


# --- verification against mesen/comp_probe.lua dumps -------------------

def load_hex(path, size):
    mem = bytearray(size)
    for line in open(path, encoding="utf-8"):
        if line.startswith("#") or not line.strip():
            continue
        a, h = line.split()
        b = bytes.fromhex(h)
        base = int(a, 16)
        mem[base:base + len(b)] = b
    return mem


def parse_state(path):
    shots = []
    for line in open(path, encoding="utf-8"):
        if not line.startswith("shot "):
            continue
        d = {}
        for k, v in re.findall(r"(\S+)=(\S+)", line):
            d[k] = v
        d["d"] = int(re.match(r"shot d=(\d+)", line).group(1))
        shots.append(d)
    return shots


def verify(rom, refdir, shotdir):
    from PIL import Image
    themes = {}
    tot_bad = 0
    for wpath in sorted(glob.glob(os.path.join(refdir, "f??_wram.txt"))):
        fid = int(os.path.basename(wpath)[1:3], 16)
        f = Field(rom, fid, themes)
        w = load_hex(wpath, 0x10000)
        wd = [w[0x2000 + 2 * i] | w[0x2001 + 2 * i] << 8 for i in range(0x1000)]
        tm_ok = sum(a == b for a, b in zip(f.words, wd))
        cell_ok = sum(f.cells[i] == w[0x4100 + i] for i in range(0x1000))
        cnt_ok = (w[0x5400] | w[0x5401] << 8) == f.count
        mask_ok = bytes(w[0x5402:0x5502]) == bytes(f.mask)
        msg = "field %02X: tilemap %d/4096, cells %d/4096, count %s, mask %s" % (
            fid, tm_ok, cell_ok, "ok" if cnt_ok else "BAD", "ok" if mask_ok else "BAD")
        bad = tm_ok != 4096 or not cnt_ok or not mask_ok
        vpath = wpath.replace("_wram", "_vram")
        cpath = wpath.replace("_wram", "_cgram")
        if os.path.exists(vpath):
            v = load_hex(vpath, 0x10000)
            t_ok = sum(bytes(v[t * 32:t * 32 + 32]) == d for t, d in f.tiles.items())
            msg += ", tiles %d/%d" % (t_ok, len(f.tiles))
            bad |= t_ok != len(f.tiles)
            # BG2 chr (80:E3AB) at VRAM word $4800 = byte $9000
            ptr, chr_, _ = bg2_picture(rom, f.theme_index)
            msg += ", BG2 chr %s" % ("ok" if bytes(v[0x9000:0x9000 + 0x7000]) == chr_ else "BAD")
        if os.path.exists(cpath):
            c = load_hex(cpath, 0x200)
            cg = {i: c[2 * i] | c[2 * i + 1] << 8 for i in range(256)}
            c_ok = sum(cg[i] == f.cgram[i] for i in f.cgram)
            msg += ", CGRAM %d/%d" % (c_ok, len(f.cgram))
            bad |= c_ok != len(f.cgram)
        print(msg)
        spath = wpath.replace("_wram", "_state")
        if os.path.exists(spath) and os.path.exists(cpath):
            grid, _ = render_bg1(f)
            bg2t, bg2 = bg2_grid(rom, f.theme_index)
            for s in parse_state(spath):
                png = os.path.join(shotdir, "f%02X_d%04d.png" % (fid, s["d"]))
                if not os.path.exists(png):
                    continue
                im = Image.open(png).convert("RGB")
                px = im.load()
                # two scroll sources: the game cells $0210/$0212 at the end
                # of the frame (uploaded by the next NMI, 80:83AE) and the
                # PPU's BG1 registers ($210E holds $0212 - 1)
                srcs = [("cells", int(s["w0210"], 16), int(s["w0212"], 16)),
                        ("register", int(s["ppu.layers[0].hscroll"]),
                         (int(s["ppu.layers[0].vscroll"]) + 1) & 0x3FF)]
                res = []
                for name, sx, sy in srcs:
                    water = (int(s["w0BB2"], 16) - sy)
                    lim = max(0, min(224, water))
                    ok = n = 0
                    ok2 = n2 = 0
                    for y in range(lim):
                        fy = (sy + y) & 0x1FF
                        for x in range(256):
                            fx = (sx + x) & 0x1FF
                            vv = grid[fy][fx]
                            if vv is not None:
                                n += 1
                                ok += rgb(cg.get(vv)) == px[x, y]
                            elif y < 112:
                                # BG2 picture lines: HDMA 80:E568 gives H=0,
                                # V=$18F for the first $70 lines -> map y 400+y
                                b = bg2[y][x]
                                if b is not None:
                                    n2 += 1
                                    ok2 += rgb(cg.get(b)) == px[x, y]
                    res.append("%s %03X,%03X: BG1 %d/%d (%.1f%%) BG2 %d/%d (%.1f%%)" % (
                        name, sx, sy, ok, n, 100.0 * ok / max(n, 1), ok2, n2, 100.0 * ok2 / max(n2, 1)))
                print("   shot d=%-4d water %s; %s" % (s["d"], s["w0BB2"], "; ".join(res)))
        tot_bad += bad
    print("verify: %d fields with a data mismatch" % tot_bad)
    return 1 if tot_bad else 0


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--out", default=os.path.join(TOP, "screenshots", "fields"))
    ap.add_argument("--field")
    ap.add_argument("--verify", metavar="REFDIR")
    ap.add_argument("--shots", default=os.path.join(TOP, "screenshots", "gfx"))
    args = ap.parse_args()
    rom = um_comp.Rom()
    if args.verify:
        sys.exit(verify(rom, args.verify, args.shots))
    report(rom, args.out, int(args.field, 16) if args.field else None)


if __name__ == "__main__":
    main()
