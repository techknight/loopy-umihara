#!/usr/bin/env python3
# Umihara Kawase for the Casio Loopy
# Copyright (C) 2026 Derek Quenneville
# SPDX-License-Identifier: GPL-2.0-or-later
"""Compare what an OAMDUMP=F cartridge build left in save RAM
(platform/lp_oamdump.c) with what `umhost vidcmp` writes for the same frame
under VID_OAMDUMP=F (host/vidcmp.c).

    oamdump_cmp.py CART.sav HOST.bin

In order: the SNES sprite table (a difference: the game went another way
on the cartridge), the Loopy sprite state staged for frame F (the
conversion), then what the VDP holds as published for F-1 -- OAM, palette,
every tile cell and every line of bitmap 0 (the publishing). Tile cells
0-255 hold the BG maps on the cartridge and nothing in the host model, so
they are left out. The .sav may be in either byte order.
"""
import struct
import sys

HIDDEN = 0x00F00180


def load(path):
    data = open(path, "rb").read()
    if data[:4] != b"OAM3" and data[:4] == b"AO3M":
        data = b"".join(data[i + 1:i + 2] + data[i:i + 1] for i in range(0, len(data) - 1, 2))
    if data[:4] != b"OAM3":
        sys.exit(f"{path}: no OAM3 dump")
    d = {"frame": struct.unpack(">I", data[4:8])[0], "snes": data[8:0x228], "regs": data[0x228:0x22B],
         "reload": struct.unpack(">H", data[0x22C:0x22E])[0],
         "staged": struct.unpack(">128I", data[0x230:0x430]), "cs": struct.unpack(">3H", data[0x430:0x436]),
         "pub": struct.unpack(">3H", data[0x436:0x43C]), "oam": struct.unpack(">128I", data[0x440:0x640]),
         "pal": struct.unpack(">256H", data[0x640:0x840]), "cells": struct.unpack(">2048H", data[0x840:0x1840]),
         "lines": struct.unpack(">224H", data[0x1840:0x1A00]),
         "regs2": struct.unpack(">42H", data[0x1A00:0x1A54])}
    return d


REGS = (["BG_CTRL"] + [f"BG_SCROLL{i}" for i in range(4)] + ["BG_SUBPAL0", "BG_SUBPAL1", "OBJ_CTRL",
        "OBJ_SUBPAL0", "OBJ_SUBPAL1", "CHARBASE", "BLEND", "LAYER_CTRL", "SCREENPRIO", "BACKDROP_A",
        "BACKDROP_B", "BM_CTRL", "BM_SUBPAL"]
        + [f"BM{b}_{f}" for b in range(4) for f in ("SCROLLX", "SCROLLY", "SCREENX", "SCREENY", "WIDTH", "HEIGHT")])


def loopy_entry(v):
    if v == HIDDEN:
        return "hidden"
    return (f"x {v & 0x1FF} y {(v >> 16) & 0xFF | ((v >> 9) & 1) << 8} size {(v >> 10) & 3} "
            f"pal {(v >> 12) & 3} tile {v >> 24}")


def show(what, idx, fmt=None, limit=16):
    print(f"  {what}: {len(idx)} differ" + (": " + " ".join(str(i) for i in idx[:limit]) if idx else ""))


c, h = load(sys.argv[1]), load(sys.argv[2])
print(f"cart frame {c['frame']}, host frame {h['frame']}")
if any(c["pub"]):
    print(f"  cart's publish of F-1: VCOUNT {c['pub'][0]:03X} -> {c['pub'][1]:03X}, {c['pub'][2]} bytes")
print(f"  SNES OAM: {'same' if c['snes'] == h['snes'] else 'DIFFERS'}; regs {'same' if c['regs'] == h['regs'] else 'DIFFER'}")
show("staged Loopy OAM entries", [i for i in range(128) if c["staged"][i] != h["staged"][i]])
print(f"  staged OBJ_CTRL/SUBPAL: {'same' if c['cs'] == h['cs'] else (c['cs'], h['cs'])}")
oam = [i for i in range(128) if c["oam"][i] != h["oam"][i]]
show("published OAM entries", oam)
for i in oam[:8]:
    print(f"    {i:3d}: cart {loopy_entry(c['oam'][i])} | host {loopy_entry(h['oam'][i])}")
show("palette entries", [i for i in range(256) if c["pal"][i] != h["pal"][i]])
cells = [k for k in range(256, 2048) if c["cells"][k] != h["cells"][k]]
show("tile cells (256-2047)", cells, limit=40)
print(f"    of them in the OBJ window (1536-1791): {sum(1 for k in cells if 1536 <= k < 1792)}")
show("bitmap 0 lines", [k for k in range(224) if c["lines"][k] != h["lines"][k]], limit=60)
regs = [i for i in range(42) if c["regs2"][i] != h["regs2"][i]]
print(f"  display registers: {len(regs)} differ")
for i in regs:
    print(f"    {REGS[i]}: cart {c['regs2'][i]:04X} host {h['regs2'][i]:04X}")
