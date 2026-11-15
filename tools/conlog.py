#!/usr/bin/env python3
"""Read the console speed log (CONLOG=1, platform/lp_conlog.c) from a dump
of the cartridge's save RAM: a .sav from LoopyMSE or from the Floopy Drive,
in either byte order.

Every record is 64 game frames of the same power-on run (title, then the
attract demos), so two logs compare record for record: the same game frames
in both, whatever speed either ran at.

    conlog.py SAV                     the records and a summary
    conlog.py SAV --vs SAV2           two logs side by side (fields a record
                                      and the phases a frame)
    conlog.py SAV --from N --to M     the summary over records N..M-1 only

A frame takes ceil(work / one field) fields, counted by the ROM. "wall" is
the clock over the whole record, waits included; on the console it reads
low when the BIOS's vsync wait merges clock ticks, so fields x one field
against it is a check on both.

The score (as the emulator's content-matched one: same frames, fewer fields
is faster) is the fields the first --score records took, 70 by default:
4480 game frames from power-on, the title and demo 0 with its field load.
"""
import argparse
import struct
import sys

MAGIC = b"UMC2"
REC = struct.Struct(">8I2H")


def load(path):
    data = open(path, "rb").read()
    at = data.find(MAGIC)
    if at < 0:
        swapped = bytes(b for i in range(0, len(data) - 1, 2) for b in (data[i + 1], data[i]))
        at = swapped.find(MAGIC)
        if at < 0:
            sys.exit(f"{path}: no console log (magic {MAGIC!r}) in either byte order")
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
        core, video, flip, work, worst, wall, game, fields, o1, frames = \
            REC.unpack_from(data, at + 0x20 + i * REC.size)
        recs.append(dict(core=core, video=video, flip=flip, work=work, worst=worst,
                         wall=wall, game=game, o1=o1, frames=frames, fields=fields))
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
    print("  rec    game  fields  f/frame   work   core  video   flip  worst  over%")
    for i, r in enumerate(log["recs"]):
        n = r["frames"]
        print(f"  {i:3} {r['game']:7} {r['fields']:7} {r['fields'] / n:8.3f} "
              f"{ms(log, r['work'], n):6.2f} {ms(log, r['core'], n):6.2f} {ms(log, r['video'], n):6.2f} "
              f"{ms(log, r['flip'], n):6.2f} {ms(log, r['worst']):6.1f} {100.0 * r['o1'] / n:6.1f}")


def versus(a, b):
    n = min(len(a["recs"]), len(b["recs"]))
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


def score(log, n):
    rs = log["recs"][:n]
    if len(rs) < n:
        print(f"score: only {len(rs)} records, {n} wanted")
        return
    fr = sum(r["frames"] for r in rs)
    fi = sum(r["fields"] for r in rs)
    print(f"score: the first {n} records, {fr} game frames, took {fi} fields "
          f"({fi / fr:.3f} a frame; fewer is faster)")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("sav")
    ap.add_argument("--vs")
    ap.add_argument("--from", dest="lo", type=int, default=0)
    ap.add_argument("--to", dest="hi", type=int, default=0)
    ap.add_argument("--score", type=int, default=70)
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
    summary(log, args.lo, hi)
    score(log, args.score)
    wcr3(log)


if __name__ == "__main__":
    main()
