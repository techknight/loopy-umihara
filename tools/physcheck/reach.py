# Umihara Kawase for the Casio Loopy
# Copyright (C) 2026 Derek Quenneville
# SPDX-License-Identifier: GPL-2.0-or-later
"""Per-entry reachability, cited by docs/physics.md §4 "Callers of 81:8B82":
for each entry of the given entries files (alone, no reset vector), trace
with tools/dis65816.py's Tracer and report which of the TARGET addresses its
code reaches (through branches, jumps and calls the tracer follows). The ROM
comes from tools/sfc.py.

usage: python tools/physcheck/reach.py TARGETS(comma list BB:AAAA) ENTRYFILE...
  e.g. reach.py 81:ACDB,81:AEF3,82:8B61,81:B182,81:B8FE tools/um_entries_static.txt
"""
import os
import sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from romutil import rom as _romdata  # noqa: E402
import dis65816 as D  # noqa: E402

if len(sys.argv) < 3:
    sys.exit(__doc__)
rom = _romdata()
targets = [int(t.replace(':', ''), 16) for t in sys.argv[1].split(',')]
entries = []
comments = {}
for path in sys.argv[2:]:
    for line in open(path):
        raw = line
        body = line.split('#', 1)[0].split()
        if len(body) != 2 or body[0] != 'entry':
            continue
        entries.append(body[1])
        comments[body[1]] = raw.split('#', 1)[1].strip() if '#' in raw else ''
toff = {D.snes_to_file(t, len(rom)): t for t in targets}
for s in entries:
    a, m, x, e = D.parse_entry(s)
    tr = D.Tracer(rom, D.DATA_ANCHORS)
    tr.add_entry(a, m, x, e, kind='sub')
    tr.run()
    hit = [toff[o] for o in toff if o in tr.insts]
    if hit:
        print(s, ' '.join('%02X:%04X' % (h >> 16, h & 0xFFFF) for h in sorted(hit)), '#', comments[s])
