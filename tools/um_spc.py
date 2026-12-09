#!/usr/bin/env python3
# Umihara Kawase for the Casio Loopy
# Copyright (C) 2026 Derek Quenneville
# SPDX-License-Identifier: GPL-2.0-or-later
"""Rebuild the SPC700 RAM image Umihara Kawase's sound code produces
(docs/audio.md). Everything here is read off the 65816 upload code in bank
$9D and the SPC700 receive code it talks to; nothing is measured.

1. Reset, 9D:8008: the stock IPL protocol -- wait for $BBAA, then chunks
   [u16 size][u16 dest] + data from 9D:8808; a zero size ends the list
   and its dest ($0700) is the driver's entry. The driver's first act
   ($0700-$072C) clears $00-$DE, $0100-$0712 (the clear overwrites its
   own loop at $0712 and falls out of it, see docs/audio.md) and
   $8000-$FEFF.
2. Command 3, parameter 1 (9D:81BF, from 80:88E5 and 80:8937): the
   "effect set" -- sequence data to $3100 (SPC $0FD3), its samples'
   BRR data from $4800 (9D:80C8), their directory entries from $1E00
   and instrument records from $1E80 (SPC $1086/$10AC).
3. Command 2, parameter n (9D:812A, from 80:895C): song n -- sequence
   data to $2000, samples from where the effect set's end, directory
   from $1E40, instruments from $1EE0.

The data lives in one linear "sound bank" whose 24-bit offsets
9D:87C9 turns into ROM addresses: offset 0 = 9D:A000, so file offset =
$EA000 + offset for this 1 MB image. Its header at offset 0 holds seven
3-byte pointers (9D:824A..8268, 8328..8346, 849E, 85EB, 86EB).

Usage:
  python tools/um_spc.py [ROM] [--song N] [--image out.bin] [--map] [--list]
                         [--compare DUMP.hex]

--image writes the 64 KB image (default song 5, the title); --map prints
every region written; --list the song, effect and sample tables;
--compare checks a Mesen dump (mesen/audio_probe.lua) against the image
in the regions the upload writes.
"""
import argparse
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)

IPL_LIST = (0x9D, 0x8808)       # 9D:8032/8036 LDA $8808,X
BANK_BASE = (0x9D, 0xA000)      # 9D:87D3: offset $00xxxx -> $9D:A0xx..
SAMPLE_START = 0x4800           # 9D:80C8 LDX #$4800; STX $60; STX $1860
# SPC700 receive code
SEQ_DEST = {3: 0x3100, 2: 0x2000}         # $0FD3..$0FE3
DIR_DEST = {3: 0x1E00, 2: 0x1E40}         # $1281/$12A0 -> $0224/5
INST_DEST = {3: 0x1E80, 2: 0x1EE0}        # $1281/$12A0 -> $0226/7
PATTAB = {3: 0x0222, 2: 0x0232}           # $0FE6..$0FF7 ($0222+group)


def lo(bank, addr):
    return (bank & 0x7F) * 0x8000 + (addr - 0x8000)


def load_rom(path=None):
    if path is None:
        import sfc
        path = sfc.require().path
    d = open(path, "rb").read()
    if len(d) % 0x8000 == 0x200:
        d = d[0x200:]
    return d


class Bank:
    """The sound bank: 9D:87C9's offset -> ROM address mapping."""

    def __init__(self, d):
        self.d = d

    def rom(self, off):
        """9D:87C9: the word formed by the middle and high bytes is moved
        into LoROM's upper half of banks $1D.. ($1DA0, $1E20, $1EA0, ...
        added at 9D:87D3/87DD/87E7/87F1/87FB/8801)."""
        v = off >> 8
        for lim, add in ((0x60, 0x1DA0), (0xE0, 0x1E20), (0x160, 0x1EA0),
                         (0x1E0, 0x1F20), (0x260, 0x1FA0)):
            if v < lim:
                break
        else:
            add = 0x2020
        v += add
        bank, addr = v >> 8, ((v & 0xFF) << 8) | (off & 0xFF)
        return lo(bank, addr)

    def b(self, off):
        return self.d[self.rom(off)]

    def w(self, off):
        return self.b(off) | (self.b(off + 1) << 8)

    def p3(self, off):
        return self.b(off) | (self.b(off + 1) << 8) | (self.b(off + 2) << 16)

    def bytes(self, off, n):
        return bytes(self.b(off + i) for i in range(n))

    def header(self):
        # 0 effect-set sequence list, 1 song sequence list, 2 effect-set
        # sample lists, 3 song sample lists, 4 sample data, 5 sample
        # directory words, 6 instrument records
        return [self.p3(3 * i) for i in range(7)]


def walk(d, off):
    chunks = []
    while True:
        size = d[off] | (d[off + 1] << 8)
        dest = d[off + 2] | (d[off + 3] << 8)
        off += 4
        if size == 0:
            return chunks, dest
        chunks.append((off - 4, dest, d[off:off + size]))
        off += size


def seq_block(bk, cmd, n):
    """9D:8236..8321: pointer = list[(n-1)*3]; [u16 size][u16 unused]
    then size bytes. The SPC puts the first two into $0222+group and the
    rest at $3100/$2000 ($0FD3)."""
    h = bk.header()
    lst = h[0] if cmd == 3 else h[1]
    p = bk.p3(lst + ((n - 1) & 0xFF) * 3)
    size = bk.w(p)
    dest_field = bk.w(p + 2)
    data = bk.bytes(p + 4, size)
    return p, size, dest_field, data


def sample_list(bk, cmd, n):
    """9D:8322..8391: 16 sample ids at list[(n-1)*16]; 0 ends."""
    h = bk.header()
    lst = h[2] if cmd == 3 else h[3]
    raw = bk.bytes(lst + (((n - 1) & 0xFF) << 4), 16)
    out = []
    for i in raw:
        if i == 0:
            break
        out.append(i)
    return out


def sample(bk, sid):
    """9D:84D0..8564 (data: [u16 size][u16 base] + BRR at list4[id*3])
    and 9D:8626..8696 (list5[id*3]: [u16 start][u16 loop], both relative
    to base)."""
    h = bk.header()
    p = bk.p3(h[4] + sid * 3)
    size = bk.w(p)
    base = bk.w(p + 2)
    q = bk.p3(h[5] + sid * 3)
    start, loop = bk.w(q), bk.w(q + 2)
    return dict(ptr=p, size=size, base=base, data=bk.bytes(p + 4, size),
                start=start, loop=loop)


def instrument(bk, sid):
    """9D:870C..87A4: list6[id*6], bytes 1..5 (byte 0 skipped at 8732)
    after the id: ADSR1, ADSR2, GAIN, pitch multiplier hi, lo."""
    h = bk.header()
    return bk.bytes(h[6] + sid * 6 + 1, 5)


def upload(image, bk, cmd, n, base, regions):
    """One command-2/3 upload into a fresh context (the path taken every
    time in play: 9D:81C7 clears the song context after each command 3,
    and the effect set never changes). Returns the free address after
    the samples (9D:8458 / 856D: $1962[Y] = $1960[Y] + size)."""
    p, size, dest_field, data = seq_block(bk, cmd, n)
    group = PATTAB[cmd]
    image[group:group + 2] = data[:2]
    regions.append((f"cmd{cmd}.{n} pattern table ptr", group, 2))
    dst = SEQ_DEST[cmd]
    image[dst:dst + size - 2] = data[2:]
    regions.append((f"cmd{cmd}.{n} sequence (bank {p:#x}, field {dest_field:#06x})",
                    dst, size - 2))
    ids = sample_list(bk, cmd, n)
    last_base = None
    ents = []
    for k, sid in enumerate(ids):
        s = sample(bk, sid)
        if s["size"] % 3:
            sys.exit(f"um_spc: sample {sid} size not a multiple of 3")
        image[base:base + s["size"]] = s["data"]
        regions.append((f"cmd{cmd}.{n} sample {sid} BRR", base, s["size"]))
        ents.append((sid, base, s))
        last_base = s["base"]   # $191C: the last uploaded sample's word
        base += s["size"]
    d0 = DIR_DEST[cmd]
    for k, (sid, at, s) in enumerate(ents):
        st = (s["start"] - last_base + at) & 0xFFFF     # 9D:869A..86A1
        lp = (s["loop"] - last_base + at) & 0xFFFF      # 9D:86C6..86CD
        image[d0 + 4 * k:d0 + 4 * k + 4] = bytes(
            [st & 0xFF, st >> 8, lp & 0xFF, lp >> 8])
    regions.append((f"cmd{cmd}.{n} directory", d0, 4 * len(ents)))
    i0 = INST_DEST[cmd]
    image[i0:i0 + 0x60] = bytes(0x60)                   # SPC $10B8..10C1
    for k, (sid, at, s) in enumerate(ents):
        image[i0 + 6 * k] = sid
        image[i0 + 6 * k + 1:i0 + 6 * k + 6] = instrument(bk, sid)
    regions.append((f"cmd{cmd}.{n} instruments", i0, 0x60))
    return base


def build(d, song=5):
    image = bytearray(0x10000)
    regions = []
    chunks, jump = walk(d, lo(*IPL_LIST))
    for src, dest, data in chunks:
        image[dest:dest + len(data)] = data
        regions.append((f"IPL chunk rom {src:#x}", dest, len(data)))
    # $0700-$0712 cleared by the driver's own init loop ($0712 MOV
    # [$48]+Y,A reaching page 7).
    image[0x0700:0x0713] = bytes(0x13)
    bk = Bank(d)
    end = upload(image, bk, 3, 1, SAMPLE_START, regions)
    if song:
        upload(image, bk, 2, song, end, regions)
    return bytes(image), regions, jump


def list_tables(d):
    bk = Bank(d)
    h = bk.header()
    print("header:", " ".join(f"{x:#07x}" for x in h))
    for n in range(1, 11):
        p, size, field, data = seq_block(bk, 2, n)
        print(f"song {n:2d}: bank {p:#07x} size {size:#06x} field {field:#06x}"
              f" samples {sample_list(bk, 2, n)}")
    p, size, field, data = seq_block(bk, 3, 1)
    print(f"effect set 1: bank {p:#07x} size {size:#06x} field {field:#06x}"
          f" samples {sample_list(bk, 3, 1)}")
    for sid in range(1, 29):
        s = sample(bk, sid)
        ins = instrument(bk, sid)
        print(f"sample {sid:2d}: size {s['size']:5d} loop +{s['loop'] - s['base']:5d}"
              f" ADSR {ins[0]:02X} {ins[1]:02X} GAIN {ins[2]:02X}"
              f" mult {ins[3]:02X}{ins[4]:02X}")


def compare(image, regions, path):
    dump = bytearray(0x10000)
    for line in open(path):
        a, _, rest = line.strip().partition(" ")
        if not a:
            continue
        bs = bytes.fromhex(rest)
        a = int(a, 16)
        dump[a:a + len(bs)] = bs
    total = bad = 0
    for name, at, n in regions:
        diff = [i for i in range(at, at + n) if image[i] != dump[i]]
        total += n
        bad += len(diff)
        tag = "ok" if not diff else f"{len(diff)} differ, first ${diff[0]:04X}"
        print(f"  ${at:04X}+{n:5d} {name}: {tag}")
    print(f"compared {total} bytes, {bad} differ")
    return bad


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("rom", nargs="?")
    ap.add_argument("--song", type=int, default=5)
    ap.add_argument("--image")
    ap.add_argument("--map", action="store_true")
    ap.add_argument("--list", action="store_true")
    ap.add_argument("--compare")
    args = ap.parse_args()
    d = load_rom(args.rom)
    image, regions, entry = build(d, args.song)
    if args.list:
        list_tables(d)
    if args.map:
        for name, at, n in regions:
            print(f"  ${at:04X}..${at + n - 1:04X} ({n:5d}) {name}")
        print(f"  IPL jump ${entry:04X}")
    if args.image:
        os.makedirs(os.path.dirname(os.path.abspath(args.image)), exist_ok=True)
        open(args.image, "wb").write(image)
        print(f"wrote {args.image}")
    if args.compare:
        sys.exit(1 if compare(image, regions, args.compare) else 0)


# dis_spc700.py interface: blocks(d) / build(d, b, alt) -> image, cmap, entry
class _Chunk:
    def __init__(self, dest, size):
        self.src, self.dest, self.size, self.data = 0, dest, size, b""


def blocks(d):
    return {}


_build_full = build


def build_for_dis(d, b=None, alt=False):
    image, regions, entry = _build_full(d, 5)
    cmap = [("R", _Chunk(at, n)) for name, at, n in regions]
    return image, cmap, entry


if __name__ == "__main__":
    main()
