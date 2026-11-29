#!/usr/bin/env python3
# Umihara Kawase for the Casio Loopy
# Copyright (C) 2026 Derek Quenneville
# SPDX-License-Identifier: GPL-2.0-or-later
"""Diff the disassembler's coverage report against what the docs cite.

    python tools/cited.py REPORT docs/*.md [more files...]

REPORT is the file `dis65816.py --report` wrote.  Every `sub_XXXXXX` /
`loc_XXXXXX` label and every `BB:AAAA` address in the named files counts
as a citation of the routine whose block contains it.  Two lists come out:

  * reached but never cited -- code the trace entered that no document
    has read, biggest first.  This is the unread-code queue.
  * cited but never reached -- a doc names a routine the trace does not
    know, i.e. either the trace is missing an entry or the doc is wrong.

Addresses are normalised to the low 23 bits so $80:xxxx and $00:xxxx are
the same routine.
"""
import re, sys, bisect

LABEL = re.compile(r'\b(?:sub|loc)_([0-9A-Fa-f]{6})\b')
BANKADDR = re.compile(r'(?<![0-9A-Fa-f$])\$?([0-9A-Fa-f]{2}):([0-9A-Fa-f]{4})\b')

def load_report(path):
    subs = {}           # addr -> (callers, insts, bytes)
    for line in open(path, encoding='utf-8'):
        m = re.match(r'sub_([0-9A-F]{6})\s+(\d+)\s+(\d+)\s+(\d+)', line)
        if m:
            subs[int(m.group(1), 16)] = tuple(int(g) for g in m.groups()[1:])
    return subs

def main():
    if len(sys.argv) < 3:
        sys.exit(__doc__)
    subs = load_report(sys.argv[1])
    starts = sorted(subs)
    cited = set()          # routine start addresses that some file cites
    strays = set()         # cited addresses inside no reached routine
    for path in sys.argv[2:]:
        text = open(path, encoding='utf-8', errors='replace').read()
        addrs = set()
        for m in LABEL.finditer(text):
            addrs.add(int(m.group(1), 16) & 0x7FFFFF)
        for m in BANKADDR.finditer(text):
            bank = int(m.group(1), 16)
            if bank in (0x7E, 0x7F) or (bank & 0x7F) > 0x0F:
                continue            # WRAM, or not a ROM bank on this board
            a = int(m.group(2), 16)
            if a < 0x8000:
                continue            # WRAM mirror / registers
            addrs.add(((bank & 0x7F) << 16) | a)
        for a in addrs:
            i = bisect.bisect_right(starts, a) - 1
            if i < 0:
                strays.add(a)
                continue
            s = starts[i]
            _, insts, nbytes = subs[s]
            if a < s + max(nbytes, 1):
                cited.add(s)
            elif a in subs:
                cited.add(a)
            else:
                strays.add(a)
    unread = [(subs[s][2], s) for s in subs if s not in cited]
    unread.sort(reverse=True)
    print(f'; routines reached {len(subs)}, cited {len(cited)}, '
          f'uncited {len(unread)} ({sum(b for b, _ in unread)} bytes)')
    print('; --- reached but never cited (bytes, callers) ---')
    for nbytes, s in unread:
        callers = subs[s][0]
        print(f'sub_{s:06X}  {nbytes:6d}  {callers:3d}')
    print('; --- cited but inside no reached routine ---')
    for a in sorted(strays):
        print(f'{(a >> 16) | 0x80:02X}:{a & 0xFFFF:04X}')

if __name__ == '__main__':
    main()
