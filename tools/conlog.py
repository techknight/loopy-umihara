#!/usr/bin/env python3
# Umihara Kawase for the Casio Loopy
# Copyright (C) 2026 Derek Quenneville
# SPDX-License-Identifier: GPL-2.0-or-later
"""Read the console speed log (CONLOG=1, platform/lp_conlog.c) from a dump
of the cartridge's save RAM: a .sav from LoopyMSE or from the Floopy Drive,
in either byte order.

Every record is 128 game frames (64 in the older 'UMC2' logs; 255 in
AUTOPILOT builds, which play an input schedule) of the same power-on run
(title, then the attract demos, or the schedule), so two logs compare record
for record: the same game frames in both, whatever speed either ran at.
'UMC3' records also carry the game's field number ($025B) at their end.

    conlog.py SAV                     the records and a summary
    conlog.py SAV --vs SAV2           two logs side by side (fields a record
                                      and the phases a frame), and play
                                      alone (records without a field load)
    conlog.py SAV --from N --to M     the summary over records N..M-1 only

A frame takes ceil(work / one field) fields, counted by the ROM. "wall" is
the clock over the whole record, waits included; on the console it reads
low when the BIOS's vsync wait merges clock ticks, so fields x one field
against it is a check on both.

The score (as the emulator's content-matched one: same frames, fewer fields
is faster) is the fields the first --score game frames took, 4480 by
default: from power-on, the title and the first demo with its field load.
"""
import argparse
import struct
import sys

REC2 = struct.Struct(">8I2H")      # 'UMC2': ... u16 over, u16 frames
REC3 = struct.Struct(">8IH2B")     # 'UMC3': ... u16 over, u8 field, u8 frames


def find(data):
    for magic in (b"UMC3", b"UMC2"):
        at = data.find(magic)
        if at >= 0:
            return at, magic
    return -1, None


def load(path):
    data = open(path, "rb").read()
    at, magic = find(data)
    if at < 0:
        swapped = bytes(b for i in range(0, len(data) - 1, 2) for b in (data[i + 1], data[i]))
        at, magic = find(swapped)
        if at < 0:
            sys.exit(f"{path}: no console log ('UMC2' or 'UMC3') in either byte order")
        data = swapped
    nrec, per, hz, field = struct.unpack_from(">4I", data, at + 4)
    date = data[at + 0x14:at + 0x20].split(b"\0")[0].decode("ascii", "replace")
    w3 = None
    if data[at + 0x17E4:at + 0x17E8] == b"W3T1":
        (start, now, ref, td0, td1, tf0, tf1, dfail, ffail, stage, flags, last) = \
            struct.unpack_from(">HHI4H4BH", data, at + 0x17E8)
        w3 = dict(start=start, now=now, ref=ref, td0=td0, td1=td1, tf0=tf0, tf1=tf1,
                  dfail=dfail, ffail=ffail, stage=stage, flags=flags, last=last)
    recs = []
    for i in range(nrec):
        if magic == b"UMC3":
            core, video, flip, work, worst, wall, game, fields, o1, fno, frames = \
                REC3.unpack_from(data, at + 0x20 + i * REC3.size)
        else:
            core, video, flip, work, worst, wall, game, fields, o1, frames = \
                REC2.unpack_from(data, at + 0x20 + i * REC2.size)
            fno = None
        recs.append(dict(core=core, video=video, flip=flip, work=work, worst=worst,
                         wall=wall, game=game, o1=o1, frames=frames, fields=fields, fno=fno))
    return dict(path=path, per=per, hz=hz, field=field, date=date, recs=recs, w3=w3)


STAGES = {1: "started", 2: "data reference taken", 3: "cartridge-code reference taken",
          4: "WCR3 switched", 5: "data passes done", 6: "cartridge-code passes running",
          7: "cartridge-code passes done", 8: "game started"}


def wcr3(log):
    """The WCR3TEST report (platform/lp_wcr3.c), if the ROM had one."""
    w = log["w3"]
    if not w:
        return
    print(f"WCR3 test: stage {w['stage']} ({STAGES.get(w['stage'], '?')}), "
          f"WCR3 {w['start']:04X} -> {w['now']:04X}, at the last record {w['last']:04X}")
    if w["flags"] & 1:
        print("  WCR3 did not read A800 (an emulator reads 0), so nothing was changed")
    if w["flags"] & 4:
        print("  the two code paths disagreed even at the BIOS's setting")
    print(f"  data passes (code in work RAM): {w['dfail']} of 8 differed; "
          f"one pass {w['td0'] / 10:.1f} ms at the BIOS's setting, {w['td1'] / 10:.1f} at the test's"
          + (f" ({w['td1'] / w['td0']:.3f})" if w["td0"] else ""))
    print(f"  cartridge-code passes: {w['ffail']} of 4 differed; "
          f"one pass {w['tf0'] / 10:.1f} ms at the BIOS's setting, {w['tf1'] / 10:.1f} at the test's"
          + (f" ({w['tf1'] / w['tf0']:.3f})" if w["tf0"] else ""))
    if w["flags"] & 2:
        print("  failed: WCR3 was put back to the BIOS's A800 for the game")


def ms(log, counts, frames=1):
    return 1000.0 * counts / log["hz"] / max(frames, 1)


def summary(log, lo, hi, label=""):
    rs = log["recs"][lo:hi]
    if not rs:
        return
    fr = sum(r["frames"] for r in rs)
    fi = sum(r["fields"] for r in rs)
    tot = {k: sum(r[k] for r in rs) for k in ("core", "video", "flip", "work", "wall")}
    other = tot["work"] - tot["core"] - tot["video"] - tot["flip"]
    over1 = sum(r["o1"] for r in rs)
    print(f"{label}records {lo}..{hi - 1}: {fr} game frames in {fi} fields = "
          f"{fi / fr:.3f} fields a frame ({60.0 * fr / fi:.1f} game frames a second)")
    print(f"  a frame: work {ms(log, tot['work'], fr):6.2f} ms = core {ms(log, tot['core'], fr):6.2f}"
          f" + video {ms(log, tot['video'], fr):5.2f} + flip {ms(log, tot['flip'], fr):5.2f}"
          f" + loop {ms(log, other, fr):5.2f}")
    print(f"  frames over a field {100.0 * over1 / fr:5.1f}%, worst "
          f"{max(ms(log, r['worst']) for r in rs):6.1f} ms; wall {ms(log, tot['wall']):9.0f} ms"
          f" against fields x 1/60 s {1000.0 * fi / 60:9.0f}")


def table(log):
    print(f"{log['path']}: built {log['date']}, {len(log['recs'])} records of {log['per']} frames")
    print("  rec    game  fields  f/frame   work   core  video   flip  worst  over%  field")
    for i, r in enumerate(log["recs"]):
        n = r["frames"]
        fno = "" if r["fno"] is None else f"{r['fno']:5}"
        print(f"  {i:3} {r['game']:7} {r['fields']:7} {r['fields'] / n:8.3f} "
              f"{ms(log, r['work'], n):6.2f} {ms(log, r['core'], n):6.2f} {ms(log, r['video'], n):6.2f} "
              f"{ms(log, r['flip'], n):6.2f} {ms(log, r['worst']):6.1f} {100.0 * r['o1'] / n:6.1f}  {fno}")


def by_field(log):
    """Runs of records in one field number, and their speed ('UMC3')."""
    rs = log["recs"]
    if not rs or rs[0]["fno"] is None:
        return
    print("runs of one field number (a record is counted in the field at its end):")
    print("  records    field  game frames      fields  f/frame  core ms  video ms")
    i = 0
    while i < len(rs):
        j = i
        while j + 1 < len(rs) and rs[j + 1]["fno"] == rs[i]["fno"]:
            j += 1
        run = rs[i:j + 1]
        fr = sum(r["frames"] for r in run)
        fi = sum(r["fields"] for r in run)
        core = sum(r["core"] for r in run)
        video = sum(r["video"] for r in run)
        print(f"  {i:3}..{j:3}  {rs[i]['fno']:5}  {run[0]['game'] - run[0]['frames'] + 1:5}..{run[-1]['game']:5}"
              f"  {fi:7}  {fi / fr:7.3f}  {ms(log, core, fr):7.2f}  {ms(log, video, fr):8.2f}")
        i = j + 1


def versus(a, b):
    n = min(len(a["recs"]), len(b["recs"]))
    if a["per"] != b["per"]:
        sys.exit(f"records of {a['per']} and {b['per']} frames: not comparable record for record")
    print(f"A {a['path']} ({a['date']})\nB {b['path']} ({b['date']})")
    print("  rec    game   fields A  B   B/A    core A    B  B/A    video A   B")
    for i in range(n):
        ra, rb = a["recs"][i], b["recs"][i]
        if ra["game"] != rb["game"]:
            print(f"  {i:3}: game frame {ra['game']} against {rb['game']}: not the same run")
        ca, cb = ms(a, ra["core"], ra["frames"]), ms(b, rb["core"], rb["frames"])
        va, vb = ms(a, ra["video"], ra["frames"]), ms(b, rb["video"], rb["frames"])
        print(f"  {i:3} {ra['game']:7} {ra['fields']:8} {rb['fields']:3} {rb['fields'] / ra['fields']:5.2f}"
              f" {ca:8.2f} {cb:5.2f} {cb / ca if ca else 0:4.2f} {va:8.2f} {vb:5.2f}")
    fa = sum(r["fields"] for r in a["recs"][:n])
    fb = sum(r["fields"] for r in b["recs"][:n])
    print(f"over {n} records: A {fa} fields, B {fb} ({fb / fa:.3f} of A)")
    # Play alone: records holding a field load (a frame of over half a
    # second, the screen off) set apart, as a whole game's loads are few
    # long frames that would swamp the play around them.
    play = [i for i in range(n)
            if ms(a, a["recs"][i]["worst"]) <= 500 and ms(b, b["recs"][i]["worst"]) <= 500]
    if play and len(play) < n:
        fr = sum(a["recs"][i]["frames"] for i in play)
        pa = sum(a["recs"][i]["fields"] for i in play)
        pb = sum(b["recs"][i]["fields"] for i in play)
        print(f"play ({len(play)} records without a load, {fr} game frames): "
              f"{pa / fr:.3f} -> {pb / fr:.3f} fields a frame ({100.0 * (pb - pa) / pa:+.1f}%); "
              f"core {sum(ms(a, a['recs'][i]['core']) for i in play) / fr:.2f} -> "
              f"{sum(ms(b, b['recs'][i]['core']) for i in play) / fr:.2f} ms, "
              f"video {sum(ms(a, a['recs'][i]['video']) for i in play) / fr:.2f} -> "
              f"{sum(ms(b, b['recs'][i]['video']) for i in play) / fr:.2f} ms a frame")


def score(log, frames):
    n = frames // log["per"]
    rs = log["recs"][:n]
    if len(rs) < n:
        print(f"score: only {len(rs)} records, {n} wanted")
        return
    fr = sum(r["frames"] for r in rs)
    fi = sum(r["fields"] for r in rs)
    print(f"score: the first {fr} game frames ({n} records) took {fi} fields "
          f"({fi / fr:.3f} a frame; fewer is faster)")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("sav")
    ap.add_argument("--vs")
    ap.add_argument("--from", dest="lo", type=int, default=0)
    ap.add_argument("--to", dest="hi", type=int, default=0)
    ap.add_argument("--score", type=int, default=4480, help="game frames the score covers")
    args = ap.parse_args()
    log = load(args.sav)
    if args.vs:
        other = load(args.vs)
        versus(log, other)
        score(log, args.score)
        score(other, args.score)
        wcr3(log)
        wcr3(other)
        return
    table(log)
    hi = args.hi or len(log["recs"])
    print()
    by_field(log)
    summary(log, args.lo, hi)
    score(log, args.score)
    wcr3(log)


if __name__ == "__main__":
    main()
