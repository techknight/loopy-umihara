# Umihara Kawase for the Casio Loopy
# Copyright (C) 2026 Derek Quenneville
# SPDX-License-Identifier: GPL-2.0-or-later
"""Control flow over a full listing written by tools/dis65816.py (the lines
"  BB:AAAA <bytes> <MNEMONIC> <operand> ; o=... mx=MX"), for the static checks
of docs/physics.md (lowdp_stores.py, bank7f_writers.py). Reads only the
listing; no ROM bytes are kept here.
"""
import collections
import re

PAT = re.compile(r"^  ([0-9A-F]{2}):([0-9A-F]{4}) ((?:[0-9A-F]{2})+)\s+(\S+)(?: ([^;]*?))?\s*; o=[0-9A-F]+ mx=([01])([01])")
END = {"RTS", "RTL", "RTI", "BRK", "COP", "STP"}
BR = {"BPL", "BMI", "BNE", "BEQ", "BCC", "BCS", "BVC", "BVS"}
REGDEF = {"X": {"LDX", "TAX", "TYX", "TSX", "PLX", "INX", "DEX"},
          "Y": {"LDY", "TAY", "TXY", "PLY", "INY", "DEY"}}
PUSH = {"PHA": "A", "PHX": "X", "PHY": "Y", "PHP": "P", "PHB": "B", "PHD": "D",
        "PHK": "K", "PEA": "E", "PEI": "E", "PER": "E"}
PULL = {"PLA": "A", "PLX": "X", "PLY": "Y", "PLP": "P", "PLB": "B", "PLD": "D"}
DPST = {"STA", "STX", "STY", "STZ", "INC", "DEC", "ASL", "LSR", "ROL", "ROR", "TSB", "TRB"}
# code that runs with D != 0 (TCD/PLD in the listing: 80:BD28-BD69, bank $1D)
DNZ = [(0x80BD29, 0x80BD68), (0x1D8000, 0x1E0000)]


def fmt(a):
    return f"{a >> 16:02X}:{a & 0xFFFF:04X}"


def norm(v):
    return v | 0x800000 if (v >> 16) < 0x10 else v


def d_nonzero(a):
    return any(lo <= a < hi for lo, hi in DNZ)


class Listing:
    def __init__(self, path):
        self.ins = []
        self.subs = set()
        for line in open(path, encoding="utf-8", errors="replace"):
            m = re.match(r"^sub_([0-9A-F]{6}):", line)
            if m:
                self.subs.add(norm(int(m.group(1), 16)))
                continue
            m = PAT.match(line)
            if not m:
                continue
            bank, off, hexb, mn, opnd, mm, xx = m.groups()
            self.ins.append(dict(addr=int(bank + off, 16), bytes=bytes.fromhex(hexb), mn=mn,
                                 op=(opnd or "").strip(), m=int(mm), x=int(xx)))
        self.at = {i["addr"]: i for i in self.ins}
        self.succ = collections.defaultdict(list)
        self.calls = {}
        self.callers = collections.defaultdict(list)
        for i in self.ins:
            a, mn, op = i["addr"], i["mn"], i["op"]
            fall = a + len(i["bytes"])
            if mn in END:
                continue
            m = re.search(r"(?:sub|loc)_([0-9A-F]{6})", op)
            t = norm(int(m.group(1), 16)) if m else None
            if mn in BR:
                if t is not None:
                    self.succ[a].append(t)
                self.succ[a].append(fall)
            elif mn in ("BRA", "BRL", "JMP", "JML"):
                if t is not None:
                    self.succ[a].append(t)
            elif mn in ("JSR", "JSL"):
                self.calls[a] = t
                if t is not None:
                    self.callers[t].append(a)
                self.succ[a].append(fall)
            else:
                self.succ[a].append(fall)
        self.pred = collections.defaultdict(list)
        for a, ss in self.succ.items():
            for s in ss:
                if s in self.at:
                    self.pred[s].append(a)
        self._wsum = {}
        self._local = {}
        self.entries = set(self.subs)

    def writes_cell(self, i, cell):
        """'full'/'part'/None: does i write the direct-page word cell (D = 0)?"""
        if i["mn"] not in DPST:
            return None
        m = re.fullmatch(r"\$([0-9A-F]{2})", i["op"])
        if not m or d_nonzero(i["addr"]):
            return None
        b = int(m.group(1), 16)
        wide = (i["x"] == 0) if i["mn"] in ("STX", "STY") else (i["m"] == 0)
        lo, hi = b, b + (2 if wide else 1)
        if lo == cell and hi == cell + 2:
            return "full"
        if lo < cell + 2 and hi > cell:
            return "part"
        return None

    def is_def(self, i, loc):
        if loc in ("X", "Y"):
            return i["mn"] in REGDEF[loc]
        return self.writes_cell(i, loc) is not None

    def callee_writes(self, entry, loc):
        key = (entry, loc)
        if key in self._wsum:
            return self._wsum[key]
        self._wsum[key] = False
        work, vis, res = [entry], set(), False
        while work and not res:
            a = work.pop()
            if a in vis or a not in self.at:
                continue
            vis.add(a)
            i = self.at[a]
            if self.is_def(i, loc) and not (loc in ("X", "Y") and i["mn"] == "PL" + loc):
                res = True
                break
            if a in self.calls:
                t = self.calls[a]
                if t is None or self.callee_writes(t, loc):
                    res = True
                    break
            if i["mn"] in ("RTS", "RTL", "RTI"):
                continue
            work.extend(self.succ.get(a, []))
        self._wsum[key] = res
        return res

    def is_entry(self, a):
        return a in self.entries or a in self.callers or not self.pred.get(a)

    def local(self, start, loc):
        """Roots of register loc just before start, within the routine:
        ('const', a, v) ('dp', a, cell) ('abs', a) ('tax', a) ('tsx', a)
        ('call', site, target) ('icall', site) ('entry', a) ('pull', a)
        ('deep', a) ('step', a)."""
        key = (start, loc)
        if key in self._local:
            return self._local[key]
        self._local[key] = frozenset()
        out = set()
        if self.is_entry(start):
            out.add(("entry", start))
        stack = [(p, ()) for p in self.pred.get(start, [])]
        vis = set()
        while stack:
            a, pend = stack.pop()
            if (a, pend) in vis:
                continue
            vis.add((a, pend))
            i = self.at[a]
            mn = i["mn"]
            handled = False
            if mn in PULL:
                pend = pend + (PULL[mn],)
                if len(pend) > 8:
                    out.add(("deep", a))
                    continue
                handled = True
            elif mn in PUSH and pend:
                top, pend = pend[-1], pend[:-1]
                if not pend and top == loc:
                    if mn == "PH" + loc:
                        out |= self.local(a, loc)
                    else:
                        out.add(("pull", a))
                    continue
                handled = True
            if not handled and not pend:
                if mn in REGDEF[loc]:
                    if mn in ("INX", "DEX", "INY", "DEY"):
                        out.add(("step", a))
                        out |= self.local(a, loc)
                        continue
                    if mn in ("TYX", "TXY"):
                        out |= self.local(a, "Y" if mn == "TYX" else "X")
                        continue
                    if mn in ("TAX", "TAY"):
                        out.add(("tax", a))
                        continue
                    if mn == "TSX":
                        out.add(("tsx", a))
                        continue
                    m = re.fullmatch(r"#\$([0-9A-F]+)", i["op"])
                    if m:
                        out.add(("const", a, int(m.group(1), 16)))
                        continue
                    m = re.fullmatch(r"\$([0-9A-F]{2})", i["op"])
                    if m and not d_nonzero(a):
                        out.add(("dp", a, int(m.group(1), 16)))
                        continue
                    out.add(("abs", a))
                    continue
                if a in self.calls:
                    t = self.calls[a]
                    if t is None:
                        out.add(("icall", a))
                        continue
                    if self.callee_writes(t, loc):
                        out.add(("call", a, t))
                        continue
            if self.is_entry(a) and not pend:
                out.add(("entry", a))
                continue
            for p in self.pred.get(a, []):
                stack.append((p, pend))
        res = frozenset(out)
        self._local[key] = res
        return res

    def returns_of(self, t):
        out, work, vis = [], [t], set()
        while work:
            a = work.pop()
            if a in vis or a not in self.at:
                continue
            vis.add(a)
            if self.at[a]["mn"] in ("RTS", "RTL"):
                out.append(a)
                continue
            if self.at[a]["mn"] in END:
                continue
            work.extend(self.succ.get(a, []))
        return out
