#!/usr/bin/env python3
# Umihara Kawase for the Casio Loopy
# Copyright (C) 2026 Derek Quenneville
# SPDX-License-Identifier: GPL-2.0-or-later
"""Decompressor for the original's LZ format (80:8F34, docs/gfx.md).

  um_comp.py BB:AAAA [--out FILE] [--len N]
      decompress the stream at that SNES address; prints the output length,
      the compressed length and SHA-1, and writes the bytes to FILE if given
      (FILE must be outside the repository: it is ROM-derived).
  um_comp.py --streams
      list every stream the field loader (80:AF87) decompresses, with SHA-1.
  um_comp.py --selftest [--ref DIR]
      decompress those streams and compare them, segment by segment, with
      the decompressor output dumped from Mesen (mesen/comp_probe.lua ->
      <ref>/gfx/comp_segments.txt). Prints one "sha1 <addr> <hex>" line per
      stream for test/golden/comp_sha1.txt. Exit status 1 on any mismatch.

Format (80:8F34-9021), one pass over the source, which stays in its bank
(Y is 16-bit, 80:8F3D):
  - a flag byte gives 8 flags, MSB first (80:8F57-8F6C);
  - flag 0: one literal byte (80:8F6E-8F79);
  - flag 1: control byte c (80:8F9E). n = c >> 4, o = c & $0F.
      n != 0          : count = n + 1                     (2..16)
      n == 0, next b  : b != 0 -> count = b + 1           (2..256)
      n == 0, b == 0  : next word w (little-endian); w == 0 ends the
                        stream (80:8FC5 -> 80:901E), else count = w + 1
    Copy count bytes from a 16-byte ring of the most recent output bytes
    (ring starts zeroed, 80:8F43-8F53), starting at slot (pos + o) & $0F
    where pos is the next slot to be written (80:8FCA-8FD9); each copied
    byte is also written back to the ring (80:8FDC-8FF9). The copy is
    therefore a back-reference of distance 16 - o (o = 0 -> 16) and may
    overlap its own output.
  - after every output byte a 16-bit countdown ($86) is decremented; at 0
    the caller's callback [$83] runs (80:8F88, 80:8FFF), which moves the
    output pointer $90 and re-arms $86. Callbacks do not touch the ring.
"""
import argparse
import hashlib
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
TOP = os.path.normpath(os.path.join(HERE, "..", ".."))
sys.path.insert(0, HERE)
import sfc  # noqa: E402


def parse_addr(s):
    s = s.replace("$", "")
    if ":" in s:
        b, a = s.split(":")
        return (int(b, 16) << 16) | int(a, 16)
    return int(s, 16)


class Rom:
    def __init__(self, rom=None):
        self.rom = rom or sfc.require()

    def byte(self, addr):
        return self.rom.data[sfc.Rom.lorom(addr)]

    def bytes(self, addr, n):
        return self.rom.read_lorom(addr, n)


def decompress(rom, addr, limit=0x40000):
    """Return (output bytes, compressed length). addr is 24-bit SNES."""
    bank = addr & 0xFF0000
    y = addr & 0xFFFF
    start = y
    out = bytearray()
    ring = [0] * 16
    pos = 0

    def rd():
        nonlocal y
        if y < 0x8000:
            raise ValueError("stream left ROM space in bank %02X" % (bank >> 16))
        v = rom.byte(bank | y)
        y = (y + 1) & 0xFFFF  # INY, 16-bit, bank fixed (80:8F5A)
        return v

    def put(v):
        nonlocal pos
        out.append(v)
        ring[pos] = v
        pos = (pos + 1) & 0x0F

    while True:
        flags = rd()
        for _ in range(8):
            c = rd()
            bit = flags & 0x80
            flags = (flags << 1) & 0xFF
            if not bit:
                put(c)
                continue
            n = c >> 4
            if n:
                count = n + 1
            else:
                b = rd()
                if b:
                    count = b + 1
                else:
                    lo = rd()
                    hi = rd()
                    w = lo | (hi << 8)
                    if w == 0:
                        return bytes(out), (y - start) & 0xFFFF
                    count = w + 1
            src = (pos + (c & 0x0F)) & 0x0F
            for _ in range(count):
                v = ring[src]
                put(v)
                src = (src + 1) & 0x0F
            if len(out) > limit:
                raise ValueError("runaway stream at %06X" % addr)


# --- the streams the field loader decompresses (80:AF87) -----------------

FIELD_PTRS = 0x81F218  # 64 words, bank $81 (80:9093)
THEME_TABLE = 0x80AE80  # 8 bytes per theme: ptr A, ptr B (80:AFE4-B00F)


def field_records(rom):
    ptrs = [rom.byte(FIELD_PTRS + 2 * i) | rom.byte(FIELD_PTRS + 2 * i + 1) << 8
            for i in range(64)]
    return ptrs


def loader_streams(rom):
    """[(addr, kind)] in ROM order of first use."""
    seen = []
    ptrs = field_records(rom)
    themes = set()
    for p in sorted(set(ptrs)):
        rec = 0x810000 | p
        a = rom.byte(rec) | rom.byte(rec + 1) << 8 | rom.byte(rec + 2) << 16
        seen.append((a, "field"))
        themes.add(rom.byte(rec + 3) & 7)
    for t in sorted(themes):
        e = THEME_TABLE + 8 * t
        a = rom.byte(e) | rom.byte(e + 1) << 8 | rom.byte(e + 2) << 16
        b = rom.byte(e + 3) | rom.byte(e + 4) << 8 | rom.byte(e + 5) << 16
        seen.append((a, "themeA"))
        if b & 0xFFFF:  # 80:B005-B008: word 0 = no second stream
            seen.append((b, "themeB"))
    out, done = [], set()
    for a, k in seen:
        if a not in done:
            done.add(a)
            out.append((a, k))
    return out


def load_segments(path):
    """comp_probe.lua output: 'S <src>' starts a call, 'G <base> <hex>' one
    output segment (from the output pointer to the callback/end), 'E <src>
    <srcend>' ends it."""
    calls = {}
    cur = None
    for line in open(path, encoding="utf-8"):
        f = line.split()
        if not f:
            continue
        if f[0] == "S":
            cur = {"src": int(f[1], 16), "segs": []}
        elif f[0] == "G" and cur is not None:
            cur["segs"].append((int(f[1], 16), bytes.fromhex(f[2]) if len(f) > 2 else b""))
        elif f[0] == "E" and cur is not None:
            cur["end"] = int(f[2], 16)
            calls.setdefault(cur["src"], cur)
            cur = None
    return calls


def selftest(rom, ref):
    import glob
    paths = sorted(glob.glob(os.path.join(ref, "gfx", "**", "comp_segments.txt"), recursive=True))
    calls = {}
    for path in paths:
        for k, v in load_segments(path).items():
            calls.setdefault(k, v)
    print("dumps: %s" % ", ".join(os.path.relpath(p, ref) for p in paths))
    bad = 0
    checked = 0
    for a, kind in loader_streams(rom):
        data, clen = decompress(rom, a)
        sha = hashlib.sha1(data).hexdigest()
        c = calls.get(a)
        status = "no dump"
        if c is not None:
            got = b"".join(s for _, s in c["segs"])
            srcend = (c["end"] - (a & 0xFFFF)) & 0xFFFF
            if got == data and srcend == clen:
                status = "ok (%d segments)" % len(c["segs"])
                checked += 1
            else:
                bad += 1
                i = next((k for k in range(min(len(got), len(data)))
                          if got[k] != data[k]), min(len(got), len(data)))
                status = ("MISMATCH at output byte %d (dump %d bytes, ours %d; "
                          "source length dump %d ours %d)" % (i, len(got), len(data), srcend, clen))
        print("%02X:%04X %-6s out=%6d in=%6d %s" % (a >> 16, a & 0xFFFF, kind, len(data), clen, status))
    print()
    # golden lines, same layout as test/golden/*.txt: "<sha1>  <name>"
    for a, kind in loader_streams(rom):
        data, _ = decompress(rom, a)
        print("%s  %s.%02X%04X" % (hashlib.sha1(data).hexdigest(), kind, a >> 16, a & 0xFFFF))
    print("\nselftest: %d streams matched the dump, %d mismatched" % (checked, bad))
    return 1 if bad or not checked else 0


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("addr", nargs="?")
    ap.add_argument("--out")
    ap.add_argument("--streams", action="store_true")
    ap.add_argument("--selftest", action="store_true")
    ap.add_argument("--ref", default=os.path.join(TOP, "ref"))
    args = ap.parse_args()
    rom = Rom()
    if args.selftest:
        sys.exit(selftest(rom, args.ref))
    if args.streams:
        for a, kind in loader_streams(rom):
            data, clen = decompress(rom, a)
            print("%02X:%04X %-6s out=%6d in=%6d sha1 %s" % (
                a >> 16, a & 0xFFFF, kind, len(data), clen, hashlib.sha1(data).hexdigest()))
        return
    if not args.addr:
        ap.error("address, --streams or --selftest")
    a = parse_addr(args.addr)
    data, clen = decompress(rom, a)
    print("%02X:%04X out=%d in=%d sha1 %s" % (a >> 16, a & 0xFFFF, len(data), clen,
                                             hashlib.sha1(data).hexdigest()))
    if args.out:
        with open(args.out, "wb") as f:
            f.write(data)


if __name__ == "__main__":
    main()
