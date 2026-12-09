#!/usr/bin/env python3
# Umihara Kawase for the Casio Loopy
# Copyright (C) 2026 Derek Quenneville
# SPDX-License-Identifier: GPL-2.0-or-later
"""Where the cartridge build's CPU time goes, from a LoopyMSE CPU profile.

The profile (a LoopyMSE dev build with --pc-profile, G:\\LoopyUmihara\\
loopymse-prof) charges every emulated CPU cycle to the address of the SH-1
instruction executing, so slow ROM fetches (3 cycles) and RAM fetches (1)
are weighed as the emulator runs them. With --console-cost the emulator
charges what the console does instead (data accesses, literal-pool loads,
work RAM's rows, DMA; loopymse-prof src/core/sh2/sh2_cost.h), and the
profile carries a "# split" table of what the cycles went on, printed
here first. This joins it with the build's ELF:
function and source line per address (sh-elf-addr2line, in WSL on Windows), and
for the translated chunks the 65816 instruction whose `// BBAAAA` comment
comes before that line.

  pc_profile.py PROFILE ELF [--frames N] [--top N] [--gen src/um_gen]

--frames: game frames the window covered, for per-frame figures;
--cycle-ns: the length of one emulated CPU cycle, for milliseconds.
"""
import argparse
import bisect
import collections
import os
import re
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import dis65816 as D  # noqa: E402
import sfc  # noqa: E402

COMMENT = re.compile(r"^\s*// ([0-9A-F]{6}) ")


def wsl_path(p):
    p = os.path.abspath(p).replace("\\", "/")
    return "/mnt/" + p[0].lower() + p[2:] if len(p) > 1 and p[1] == ":" else p


def sh_tool(name):
    """The command that runs the Wonderful Toolchain's sh-elf-NAME, looked for
    where scripts/build.sh looks: WONDERFUL_TOOLCHAIN if set, else
    /opt/wonderful, then ~/wonderful. On Windows those are WSL paths and the
    tool runs in WSL."""
    rel = "toolchain/gcc-sh-elf/bin/sh-elf-" + name
    tc = os.environ.get("WONDERFUL_TOOLCHAIN")
    dirs = [tc] if tc else ["/opt/wonderful", "$HOME/wonderful"]
    if os.name != "nt":
        for d in dirs:
            p = os.path.join(os.path.expandvars(d), rel)
            if os.access(p, os.X_OK):
                return [p]
    else:
        # --exec hands the probe to sh as it is, so sh expands $HOME and $d.
        probe = ("for d in " + " ".join(dirs) + "; do test -x $d/" + rel +
                 " && { echo $d/" + rel + "; exit 0; }; done; exit 1")
        r = subprocess.run(["wsl", "--exec", "sh", "-c", probe], capture_output=True, text=True)
        if r.returncode == 0 and r.stdout.strip():
            return ["wsl", r.stdout.strip()]
    sys.exit("sh-elf-%s not found in %s (the Wonderful Toolchain; "
             "scripts/setup-toolchain.sh installs it)" % (name, " or ".join(dirs)))


def resolve(elf, addrs):
    """address -> (function, file, line) via one addr2line run."""
    out = {}
    # Addresses go in on stdin: tens of thousands of them are too long for a
    # Windows command line.
    cmd = sh_tool("addr2line") + ["-f", "-C", "-e", wsl_path(elf)]
    env = dict(os.environ, MSYS_NO_PATHCONV="1")
    r = subprocess.run(cmd, input="\n".join(f"0x{a:08X}" for a in addrs) + "\n",
                       capture_output=True, text=True, env=env)
    lines = r.stdout.splitlines()
    for k, a in enumerate(addrs):
        fn = lines[2 * k] if 2 * k < len(lines) else "?"
        loc = lines[2 * k + 1] if 2 * k + 1 < len(lines) else "??:0"
        path, _, ln = loc.rpartition(":")
        ln = re.sub(r"\D.*", "", ln)
        out[a] = (fn, os.path.basename(path), int(ln) if ln else 0)
    return out


def lorom_offset(a):
    return (((a >> 16) & 0x3F) << 15) | (a & 0x7FFF)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("profile")
    ap.add_argument("elf")
    ap.add_argument("--frames", type=int, default=0, help="game frames in the window (per-frame figures)")
    ap.add_argument("--cycle-ns", type=float, default=0, help="nanoseconds per CPU cycle, for ms figures")
    ap.add_argument("--top", type=int, default=25)
    ap.add_argument("--gen", default=os.path.join(HERE, "..", "src", "um_gen"))
    ap.add_argument("--routines", help="a tools/dis65816.py listing: also total the translated "
                    "code by 65816 routine (each instruction charged to the nearest sub_ label "
                    "before it)")
    ap.add_argument("--by-line", action="append", default=[],
                    help="also list cycles per source line (and hottest addresses) for a file or function name")
    ap.add_argument("--inst-out", help="write the translated code's cycles per 65816 instruction "
                    "(ADDRESS CYCLES lines) to this file")
    args = ap.parse_args()

    counts = {}
    total = other = 0
    for line in open(args.profile):
        if line.startswith("#"):
            m = re.search(r"total (\d+) other (\d+)", line)
            if m:
                total, other = int(m.group(1)), int(m.group(2))
            elif line.startswith("# split") or line.startswith("# console"):
                print(line[2:].rstrip())
            continue
        a, n = line.split()
        counts[int(a, 16)] = int(n)
    where = resolve(args.elf, sorted(counts))

    def fmt(n):
        s = f"{n:>11,} {100 * n / max(total, 1):5.1f}%"
        if args.frames:
            s += f" {n / args.frames:>9,.0f}/frame"
            if args.cycle_ns:
                s += f" {n * args.cycle_ns / 1e6 / args.frames:6.2f} ms"
        return s

    rom = sum(n for a, n in counts.items() if a >> 24 == 0x0E)
    ram = sum(n for a, n in counts.items() if a >> 24 == 0x09)
    print(f"cycles: total {fmt(total)}")
    print(f"  cart ROM    {fmt(rom)}")
    print(f"  RAM         {fmt(ram)}")
    print(f"  elsewhere   {fmt(other)}  (BIOS, interrupts outside the cart)")

    by_file = collections.Counter()
    by_fn = collections.Counter()
    for a, n in counts.items():
        fn, f, _ = where[a]
        by_file[f] += n
        by_fn[fn] += n
    for pat in args.by_line:
        lines_c = collections.Counter()
        addr_c = collections.Counter()
        for a, n in counts.items():
            fn, f, ln = where[a]
            if pat in (fn, f):
                lines_c[(f, ln, fn)] += n
                addr_c[a] += n
        print(f"\n-- {pat}: by source line")
        for (f, ln, fn), n in lines_c.most_common(args.top):
            print(f"  {f}:{ln:<6} {fn[:28]:<28} {fmt(n)}")
        print(f"-- {pat}: hottest addresses")
        for a, n in addr_c.most_common(min(args.top, 12)):
            print(f"  {a:08X} {fmt(n)}")
    chunk_total = sum(n for f, n in by_file.items() if f.startswith("recomp_"))
    print(f"\n  translated chunks {fmt(chunk_total)}")
    print("\n-- by source file")
    for f, n in by_file.most_common(args.top):
        print(f"  {f:<24} {fmt(n)}")
    print("\n-- by function")
    for fn, n in by_fn.most_common(args.top):
        print(f"  {fn[:40]:<40} {fmt(n)}")

    # Translated code: charge to the 65816 instruction before the source line.
    rom_img = open(sfc.require().path, "rb").read()
    if len(rom_img) % 0x8000 == 0x200:
        rom_img = rom_img[0x200:]
    comments = {}
    by_inst = collections.Counter()
    for a, n in counts.items():
        fn, f, ln = where[a]
        if not f.startswith("recomp_"):
            continue
        if f not in comments:
            lines, addrs = [], []
            for i, l in enumerate(open(os.path.join(args.gen, f), encoding="utf-8"), 1):
                m = COMMENT.match(l)
                if m:
                    lines.append(i)
                    addrs.append(int(m.group(1), 16) & 0x7FFFFF)
            comments[f] = (lines, addrs)
        lines, addrs = comments[f]
        k = bisect.bisect_right(lines, ln) - 1
        by_inst[addrs[k] if k >= 0 else -1] += n
    by_kind = collections.Counter()
    for a, n in by_inst.items():
        if a < 0:
            by_kind["(chunk entry/switch)"] += n
            continue
        mn, mode = D.OPS[rom_img[lorom_offset(a)]]
        by_kind[f"{mn} {mode}"] += n
    print("\n-- translated code by 65816 instruction kind")
    for k, n in by_kind.most_common(args.top):
        print(f"  {k:<20} {fmt(n)}")
    if args.inst_out:
        with open(args.inst_out, "w") as f:
            for a, n in sorted(by_inst.items()):
                if a >= 0:
                    f.write(f"{a:06X} {n}\n")
    print("\n-- hottest 65816 instructions")
    for a, n in by_inst.most_common(args.top):
        if a < 0:
            continue
        mn, mode = D.OPS[rom_img[lorom_offset(a)]]
        print(f"  {a | 0x800000 if a < 0x400000 else a:06X} {mn} {mode:<6} {fmt(n)}")
    if args.routines:
        starts = sorted(int(l[4:10], 16) for l in open(args.routines, encoding="utf-8")
                        if l.startswith("sub_") and l[10:11] == ":")
        by_sub = collections.Counter()
        for a, n in by_inst.items():
            if a < 0:
                continue
            k = bisect.bisect_right(starts, a) - 1
            by_sub[starts[k] if k >= 0 else -1] += n
        print("\n-- translated code by 65816 routine (nearest sub_ label before)")
        for s, n in by_sub.most_common(args.top):
            name = "?" if s < 0 else f"{s | 0x800000 if s < 0x400000 else s:06X}"
            print(f"  {name}  {fmt(n)}")


if __name__ == "__main__":
    main()
