#!/usr/bin/env python3
# Umihara Kawase for the Casio Loopy
# Copyright (C) 2026 Derek Quenneville
# SPDX-License-Identifier: GPL-2.0-or-later
"""Decode Umihara Kawase's songs and sound effects into note events
(docs/audio.md). A step-by-step model of the SPC700 sequencer read off
build/spc.lst; the data comes from the RAM image tools/um_spc.py rebuilds.

Timing ($07AA..$07F6, $0F74): timer 0 runs at 8000/16 = 500 Hz (a 2 ms
tick). Each tick a group adds its tempo byte ($0202 effects, $0212 music)
to an 8-bit accumulator ($0203/$0213); a carry is one sequencer step
($0801, then $1585 for tempo and volume slides).

Per voice per step ($0801): the duration counter $0240 counts down; at 0
the track is read ($084C) up to the next note, rest or end. Otherwise the
gate counter $0241, when nonzero, counts down and keys the voice off at 0.
A note keys on only when the gate counter is 0 as it is read ($0D41) --
a note whose gate outlasts its duration slurs into the next one.

Usage:
  python tools/um_seq.py [ROM] --dump song5 | sfx3 | N   (N = song N)
  python tools/um_seq.py [ROM] --selftest [--golden PATH]
  python tools/um_seq.py [ROM] --check-log ref/audio/dsp_log.txt [--song 5]

--selftest prints the SHA-1 of every sequence's event list (the lines of
test/golden/audio_seq_sha1.txt) and compares with the golden file when it
exists. --check-log compares the key-ons, sample numbers and pitches a
Mesen run logged (mesen/audio_probe.lua) with the decoded song.
"""
import argparse
import hashlib
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import um_spc  # noqa: E402

GOLDEN = os.path.join(HERE, "..", "test", "golden", "audio_seq_sha1.txt")

PITCH_TAB = 0x1841      # $0CC5..$0CD3: 13 words, one octave
GATE_TAB = 0x187B       # $0D5B
VEL_TAB = 0x18A0        # $0D6F
VOL_TAB = 0x18B0        # $08C4
KIT_TAB = 0x1D20        # $0BFB: 4 bytes per drum: sample, pan, echo, note
INST_TAB = 0x1E80       # $126E: 6-byte records, searched by sample id
SONG_HDR = 0x2000       # $0ED1
SFX_TAB = 0x3100        # $0E60
GROUP = {"music": 0x10, "sfx": 0x00}   # $13A2 / $1394 -> $28

# Commands $50..$FF (tables $18C0/$1A20/$1B80): name, argument count.
CMDS = {
    0x50: ("jump", 2), 0x51: ("jump_if_zero", 2), 0x52: ("jump_if_nonzero", 2),
    0x60: ("counter", 1), 0x61: ("counter_inc", 0), 0x62: ("counter_dec", 0),
    0xB0: ("adsr", 2), 0xC1: ("noise_on", 0), 0xC2: ("noise_off", 0),
    0xC4: ("echo_setup", 5), 0xC5: ("echo_on", 0), 0xC6: ("echo_off", 0),
    0xC8: ("portamento", 3), 0xC9: ("nop_c9", 0), 0xCA: ("portamento_off", 0),
    0xCC: ("nop_cc", 0), 0xCD: ("nop_cd", 0), 0xCE: ("nop_ce", 0),
    0xE0: ("pan", 1), 0xE1: ("fine_tune", 1), 0xE2: ("pan_slide", 2),
    0xE3: ("volume_slide", 2), 0xE4: ("instrument", 1),
    0xE5: ("noise_slide", 2), 0xE6: ("volume", 1), 0xE7: ("dsp_write", 2),
    0xE8: ("vibrato", 3), 0xE9: ("vibrato_off", 0), 0xEA: ("vibrato_fade", 1),
    0xEB: ("pattern_mode_off", 0), 0xEC: ("tremolo", 3), 0xED: ("tremolo_off", 0),
    0xF0: ("loop_point", 0), 0xF1: ("repeat_start", 0), 0xF2: ("repeat_exit", 0),
    0xF3: ("repeat_end", 0), 0xF4: ("call", 2), 0xF5: ("return", 0),
    0xF6: ("group_volume", 1), 0xF7: ("group_volume_fade", 2), 0xF8: ("end", 0),
    0xF9: ("tempo_slide", 2), 0xFA: ("tempo", 1), 0xFB: ("repeat_note", 0),
    0xFC: ("transpose", 1), 0xFD: ("rest", 2), 0xFE: ("pattern_mode", 0),
    0xFF: ("loop", 0),
}
for _c in range(0x70, 0x90):
    CMDS[_c] = ("noise_note", 0)
for _c in range(0x90, 0xA0):
    CMDS[_c] = ("volume_step", 0)
for _c in range(0xB1, 0xB8):
    CMDS[_c] = ("voice_dsp", 1)


def slope(diff, n):
    """$1798: signed 8.8 step of an 8-bit difference over n steps."""
    neg = diff < 0
    a = (-diff) & 0xFF if neg else diff & 0xFF
    q, r = divmod(a, n) if n else (0xFF, a)
    frac = (r * 256) // n if n else 0xFF
    v = ((q & 0xFF) << 8) | (frac & 0xFF)
    return (-v) & 0xFFFF if neg else v


class Voice:
    def __init__(self, v):
        self.v = v
        self.active = False
        self.ptr = 0
        self.dur = 1          # $0240, set to 1 at $0EB3
        self.gate = 0         # $0241 (assumed 0: $12BF does not reset it)
        self.mode = 0         # $4F bits 6 (pattern mode) and 5 (in pattern)
        self.noise = False    # $4F bit 4
        self.note = 0         # $0421
        self.fine = 0         # $02A0
        self.transpose = 0    # $02A1
        self.inst = 0         # $0280
        self.srcn = 0
        self.mult = 0
        self.vol = 0xFF       # $0321
        self.vel = 0          # $0300
        self.pan = 0x0A       # $03A1
        self.loop_ptr = 0     # $05C1
        self.call_ret = 0     # $0621
        self.pat_ret = 0      # $0641
        self.counter = 0      # $0261
        self.rep_flag = 0     # $02E0
        self.rep_ptr = 0      # $05E1
        self.rep_after = 0    # $0601
        self.vibrato = False
        self.porta = False
        self.dsp_pitch = 0    # $0681/$0682 as last written ($11A0/$11B3)
        self.sounding = False
        self.looped = False
        self.seen = set()


class Decoder:
    def __init__(self, mem, hdr, pattab, group, name, acc0=0):
        self.m = mem
        self.name = name
        self.group = group
        self.pattab = pattab
        self.tempo = mem[hdr] << 8          # $0202:$0201
        self.tslide = 0
        self.gvol = 0xFF << 8               # $0209:$0208
        self.vfade = 0
        self.acc = acc0
        self.events = []
        self.voices = [Voice(v) for v in range(8)]
        for v in range(8):
            vc = self.voices[v]
            vc.active = mem[hdr + 1 + v] != 0
            vc.ptr = self.w(hdr + 9 + 2 * v)
        self.step_no = 0
        self.tick = 0

    def w(self, a):
        return self.m[a] | (self.m[a + 1] << 8)

    def rd(self, vc):
        b = self.m[vc.ptr]
        vc.ptr = (vc.ptr + 1) & 0xFFFF
        return b

    def emit(self, vc, kind, text=""):
        self.events.append((self.step_no, self.tick, vc.v if vc else -1, kind, text))

    # $126A / $0A1D
    def set_inst(self, vc, sid):
        vc.inst = sid
        k = 0
        while self.m[INST_TAB + 6 * k] != sid:
            k += 1
            if k > 40:
                raise ValueError(f"{self.name}: sample {sid} not loaded")
        vc.srcn = k
        rec = self.m[INST_TAB + 6 * k:INST_TAB + 6 * k + 6]
        vc.mult = (rec[4] << 8) | rec[5]

    # $0CA6
    def pitch(self, vc):
        word = (vc.note << 8) | vc.fine
        n = vc.note
        if n >= 0x28:
            word += n - 0x28
        elif n < 7:
            word += 0xFF00 | (((n - 7) * 2) & 0xFF)
        word &= 0xFFFF
        frac, n = word & 0xFF, word >> 8
        q, r = divmod((n * 2) & 0xFF, 24)
        base = self.w(PITCH_TAB + r)
        nxt = self.w(PITCH_TAB + r + 2)
        diff = (nxt - base) & 0xFF
        val = (base + ((diff * frac) >> 8)) & 0xFFFF
        h17 = (val << 1) & 0xFFFF       # ASL A / ROL $49 ($0CE3)
        x = q
        if x > 7:
            h17 = 0
        while x < 7:
            h17 >>= 1
            x += 1
        h, l = (h17 >> 8) & 0xFF, h17 & 0xFF
        c0, c1 = vc.mult >> 8, vc.mult & 0xFF
        res = (c1 * h) + (c0 * l) + ((c1 * l) >> 8) + (((c0 * h) & 0xFF) << 8)
        return res & 0xFFFF

    def note_desc(self, vc):
        return (f"n={vc.note} inst={vc.inst} srcn={vc.srcn} vel={vc.vel} "
                f"vol={vc.vol} pan={vc.pan} pitch={vc.dsp_pitch:04X}"
                + (" noise" if vc.noise else ""))

    def len_gate(self, vc, flags):
        """$0D41: key on if the gate counter is 0, then duration and
        gate:velocity."""
        if vc.gate == 0:
            flags["kon7"] = True
        dur = self.rd(vc)
        gv = self.rd(vc)
        vc.dur = dur
        vc.gate = (((self.m[GATE_TAB + (gv >> 4)] + 1) * dur) // 128) & 0xFF
        vc.vel = self.m[VEL_TAB + (gv & 15)]
        flags["dur"] = dur

    def play_note(self, vc, n, flags):
        """$0C28: note + group transpose ($020F, always 0) + voice
        transpose, then length."""
        vc.note = (n + vc.transpose) & 0xFF
        flags["pitch"] = True
        self.len_gate(vc, flags)

    def read_events(self, vc, flags):
        guard = 0
        while True:
            guard += 1
            if guard > 5000:
                raise ValueError(f"{self.name} v{vc.v}: no note in 5000 bytes")
            at = vc.ptr
            b = self.rd(vc)
            if b < 0x50:
                if vc.mode & 0x40 == 0:
                    self.play_note(vc, b, flags)
                    return
                if vc.mode & 0x20 == 0:                 # $0DCB
                    vc.pat_ret = vc.ptr
                    vc.ptr = self.w(self.pattab + 2 * b)
                    vc.mode |= 0x20
                    self.emit(vc, "pattern", f"{b} @{vc.ptr:04X}")
                    continue
                k = KIT_TAB + 4 * b                     # $0BF6
                self.set_inst(vc, self.m[k])
                flags["kon5"] = True
                vc.pan = self.m[k + 1] & 0x1F
                self.play_note(vc, self.m[k + 3], flags)
                flags["drum"] = b
                return
            name, nargs = CMDS.get(b, ("nop", 0))
            if b == 0xFF and vc.mode & 0x60 == 0x60:    # $0DB6
                vc.ptr = vc.pat_ret
                vc.mode &= ~0x20
                continue
            args = [self.rd(vc) for _ in range(nargs)] if b not in (0xFD,) else []
            word = (args[0] | (args[1] << 8)) if len(args) == 2 else 0
            if b == 0x50:
                self.flow(vc, word, at)
                continue
            if b == 0x51 or b == 0x52:
                if (vc.counter == 0) == (b == 0x51):
                    self.flow(vc, word, at)
                continue
            if b == 0x60:
                vc.counter = args[0]
                continue
            if b == 0x61:
                vc.counter = (vc.counter + 1) & 0xFF
                continue
            if b == 0x62:
                vc.counter = (vc.counter - 1) & 0xFF
                continue
            if b == 0xF0:
                vc.loop_ptr = vc.ptr
                continue
            if b == 0xFF:
                self.flow(vc, vc.loop_ptr, at, loop=True)
                continue
            if b == 0xF1:
                vc.rep_flag = 1
                vc.rep_ptr = vc.ptr
                continue
            if b == 0xF2:
                if vc.rep_flag == 0:
                    vc.ptr = vc.rep_after
                continue
            if b == 0xF3:
                vc.rep_after = vc.ptr
                vc.rep_flag = (vc.rep_flag - 1) & 0xFF
                vc.ptr = vc.rep_ptr
                continue
            if b == 0xF4:
                vc.call_ret = vc.ptr
                vc.ptr = word
                continue
            if b == 0xF5:
                vc.ptr = vc.call_ret
                continue
            if b == 0xFE:
                vc.mode |= 0x40
                continue
            if b == 0xEB:
                vc.mode &= ~0x40
                continue
            if b == 0xE4:
                self.set_inst(vc, args[0])
                flags["kon5"] = True
                continue
            if b == 0xB0:
                flags["kon5"] = True
            if 0x90 <= b <= 0x9F:
                vc.vol = self.m[VOL_TAB + (b & 15)]
                self.emit(vc, "volume", f"{vc.vol}")
                continue
            if b == 0xE6:
                vc.vol = args[0]
            if b == 0xE0:
                vc.pan = args[0] & 0x1F
            if b == 0xE1:
                vc.fine = args[0]
            if b == 0xFC:
                vc.transpose = args[0]
            if b == 0xC1:
                vc.noise = True
            if b == 0xC2:
                vc.noise = False
            if b == 0xE8:
                vc.vibrato = args[2] != 0
            if b == 0xE9:
                vc.vibrato = False
            if b == 0xC8:
                vc.porta = args[1] != 0
            if b == 0xCA:
                vc.porta = False
            if b == 0xFA:                               # $08CD
                self.tempo = args[0] << 8
                self.tslide = 0
                self.emit(vc, "tempo", f"{args[0]}")
                continue
            if b == 0xF9:                               # $08DF
                n, t = args
                cur = self.tempo >> 8
                self.tslide = (n, t, slope(t - cur, n))
                self.emit(vc, "tempo_slide", f"steps={n} to={t}")
                continue
            if b == 0xF6:                               # $0B78
                self.gvol = args[0] << 8
                self.vfade = 0
            if b == 0xF7:                               # $0B8A
                n, t = args
                self.vfade = (n, t, slope(t - (self.gvol >> 8), n))
            if b == 0xF8:                               # $0BD4
                vc.active = False
                flags["koff31"] = True
                self.emit(vc, "end")
                return
            if 0x70 <= b <= 0x8F:                       # $0935
                self.emit(vc, "noise_clock", f"{b & 0x1F}")
                self.len_gate(vc, flags)
                flags["noise_note"] = True
                return
            if b == 0xFB:
                self.len_gate(vc, flags)
                return
            if b == 0xFD:                               # $0D29
                vc.dur = self.rd(vc)
                self.rd(vc)
                vc.gate = 0
                vc.vel = 0
                flags["koff6"] = True
                flags["dur"] = vc.dur
                return
            self.emit(vc, name, " ".join(f"{a:02X}" for a in args))

    def flow(self, vc, target, at, loop=False):
        key = (at, target, vc.counter, vc.rep_flag, vc.mode, vc.call_ret)
        if loop or key in vc.seen:
            if not vc.looped:
                self.emit(vc, "loop", f"@{at:04X} to {target:04X}")
            vc.looped = True
        vc.seen.add(key)
        vc.ptr = target

    def step(self):
        """$0801 for every voice, then $1585."""
        for vc in self.voices:
            if not vc.active:
                continue
            flags = {}
            vc.dur = (vc.dur - 1) & 0xFF
            if vc.dur == 0:
                self.read_events(vc, flags)
            elif vc.gate:
                vc.gate -= 1
                if vc.gate == 0:
                    flags["koff6"] = True
            self.output(vc, flags)
        # $1585: tempo slide, group volume fade
        if self.tslide:
            n, t, s = self.tslide
            self.tempo = (self.tempo + s) & 0xFFFF
            n -= 1
            if n == 0:
                self.tempo = t << 8
                self.tslide = 0
                self.emit(None, "tempo", f"{t}")
            else:
                self.tslide = (n, t, s)
        if self.vfade:
            n, t, s = self.vfade
            self.gvol = (self.gvol + s) & 0xFFFF
            n -= 1
            if n == 0:
                self.gvol = t << 8
                self.vfade = 0
            else:
                self.vfade = (n, t, s)
        if self.gvol >> 8 == 0:                         # $1611
            for vc in self.voices:
                if vc.active:
                    vc.active = False
                    if vc.sounding:
                        self.emit(vc, "off")
                        vc.sounding = False
                    self.emit(vc, "end", "group volume 0")

    def output(self, vc, f):
        """$10F2: bit 5 (instrument) and bit 7 (key on) key on; bit 6 keys
        off unless bit 7; $31 (end) keys off. KOFF is written before KON."""
        if f.get("pitch"):                  # $0CA6 at the note, bit 3
            vc.dsp_pitch = self.pitch(vc)
        kon = f.get("kon5") or f.get("kon7")
        koff = f.get("koff31") or (f.get("koff6") and not f.get("kon7"))
        if koff and vc.sounding:
            self.emit(vc, "off")
            vc.sounding = False
        if kon:
            if vc.sounding:
                self.emit(vc, "off")
            d = f" dur={f['dur']}" if "dur" in f else ""
            g = f" gate={vc.gate}" if "dur" in f else ""
            self.emit(vc, "on", self.note_desc(vc) + d + g
                      + (f" drum={f['drum']}" if "drum" in f else ""))
            vc.sounding = True
            if koff and f.get("koff6"):
                self.emit(vc, "off")
                vc.sounding = False
        elif f.get("pitch") and vc.sounding:
            self.emit(vc, "legato", self.note_desc(vc)
                      + f" dur={f['dur']} gate={vc.gate}")

    def run(self, max_ticks=2_000_000):
        while self.tick < max_ticks:
            live = [vc for vc in self.voices if vc.active]
            if not live or all(vc.looped for vc in live):
                break
            self.tick += 1
            self.acc += self.tempo >> 8
            if self.acc >= 256:
                self.acc -= 256
                self.step_no += 1
                self.step()
        for vc in self.voices:
            if vc.sounding:
                self.emit(vc, "off", "cut")
        return self.events


def sequences(d):
    """(name, image, header, pattern table, group) for songs 1..10 and
    effects 1..26."""
    out = []
    first = None
    for n in range(1, 11):
        image, _, _ = um_spc.build(d, n)
        if first is None:
            first = image
        out.append((f"song{n:02d}", image, SONG_HDR, image[0x232] | (image[0x233] << 8),
                    GROUP["music"]))
    image = first
    ptrs = []
    a = SFX_TAB
    end = image[a] | (image[a + 1] << 8)
    while a < end:
        ptrs.append(image[a] | (image[a + 1] << 8))
        a += 2
    for i, p in enumerate(ptrs):
        out.append((f"sfx{i + 1:02d}", image, p, image[0x222] | (image[0x223] << 8),
                    GROUP["sfx"]))
    return out


def decode(entry, acc0=0):
    name, image, hdr, pattab, group = entry
    dec = Decoder(image, hdr, pattab, group, name, acc0)
    ev = dec.run()
    return dec, ev


def text(name, dec, ev):
    lines = [f"# {name}"]
    for s, t, v, k, x in ev:
        lines.append(f"{s} {t} v{v} {k} {x}".rstrip())
    return "\n".join(lines) + "\n"


def find(seqs, key):
    if key.isdigit():
        key = f"song{int(key):02d}"
    kind = key.rstrip("0123456789")
    num = key[len(kind):]
    if num.isdigit():
        key = f"{kind}{int(num):02d}"
    for e in seqs:
        if e[0] == key:
            return e
    sys.exit(f"um_seq: no sequence {key}")


def check_log(d, path, song):
    """Compare logged KONs (tick, voice, SRCN, pitch) with the decode."""
    log = []
    cmd_tick = None
    srcn = {}
    pit = {}
    for line in open(path):
        if line.startswith("#"):
            continue
        p = line.split()
        tick, kind = int(p[0]), p[2]
        if kind == "CPU" and p[3] == "2140" and p[4] == "02":
            cmd_tick = tick
            log = []
        elif kind == "SRCN":
            srcn[int(p[3], 16) >> 4] = int(p[4], 16)
        elif kind == "PIT":
            r = int(p[3], 16)
            v = r >> 4
            cur = pit.get(v, 0)
            if r & 15 == 2:
                cur = (cur & 0xFF00) | int(p[4], 16)
            else:
                cur = (cur & 0xFF) | (int(p[4], 16) << 8)
            pit[v] = cur
        elif kind == "KON":
            # Every key-on counts; the CPU command lines are not used to
            # split them (logs made before mesen/audio_probe.lua watched
            # $1D:2140, where the sound code writes, have none; the title
            # with no input plays only its song).
            mask = int(p[4], 16)
            for v in range(8):
                if mask & (1 << v):
                    log.append((tick, v, srcn.get(v), pit.get(v)))
    if not log:
        sys.exit("um_seq: no key-ons after a command 2 in the log")
    seqs = sequences(d)
    entry = find(seqs, str(song))
    dec, ev = decode(entry)
    ons = []
    for s_, t, v, k, x in ev:
        if k == "on":
            f = dict(kv.split("=") for kv in x.split() if "=" in kv)
            ons.append((t, v, int(f["srcn"]), int(f["pitch"], 16)))
    span = log[-1][0] - log[0][0]
    ons = [o for o in ons if o[0] - ons[0][0] <= span + 64]
    n = min(len(ons), len(log))
    same_v = sum(1 for i in range(n) if ons[i][1] == log[i][1])
    same_s = sum(1 for i in range(n) if ons[i][1] == log[i][1] and ons[i][2] == log[i][2])
    same_p = sum(1 for i in range(n) if ons[i][1] == log[i][1]
                 and (ons[i][3] & 0x3FFF) == ((log[i][3] or 0) & 0x3FFF))
    res = sorted(log[i][0] - ons[i][0] for i in range(n))
    off = res[len(res) // 2]
    hist = {}
    for i in range(n):
        r = log[i][0] - ons[i][0] - off
        hist[r] = hist.get(r, 0) + 1
    print(f"song {song}: {len(log)} logged key-ons (per voice), {len(ons)} decoded in the span")
    print(f"in order: voice {same_v}/{n}, voice+SRCN {same_s}/{n}, voice+pitch {same_p}/{n}")
    print(f"tick residual after the median offset {off}: "
          + ", ".join(f"{k:+d}:{hist[k]}" for k in sorted(hist)))
    for i in range(n):
        if ons[i][1] != log[i][1] or ons[i][2] != log[i][2] or                 (ons[i][3] & 0x3FFF) != ((log[i][3] or 0) & 0x3FFF):
            print(f"  mismatch #{i}: decoded {ons[i]} logged {log[i]}")
    return 0 if same_s == n and same_p == n else 1


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("rom", nargs="?")
    ap.add_argument("--dump")
    ap.add_argument("--selftest", action="store_true")
    ap.add_argument("--golden", default=GOLDEN)
    ap.add_argument("--check-log")
    ap.add_argument("--song", type=int, default=5)
    args = ap.parse_args()
    d = um_spc.load_rom(args.rom)
    if args.check_log:
        sys.exit(check_log(d, args.check_log, args.song))
    seqs = sequences(d)
    if args.dump:
        e = find(seqs, args.dump)
        dec, ev = decode(e)
        sys.stdout.write(text(e[0], dec, ev))
        return
    if args.selftest:
        lines = []
        for e in seqs:
            dec, ev = decode(e)
            h = hashlib.sha1(text(e[0], dec, ev).encode()).hexdigest()
            ons = sum(1 for x in ev if x[3] == "on")
            last = ev[-1][1] if ev else 0
            lines.append(f"{h}  {e[0]}")
            print(f"{h}  {e[0]}  ({ons} notes, {last} ticks)", file=sys.stderr)
        out = "\n".join(lines) + "\n"
        sys.stdout.write(out)
        if os.path.exists(args.golden):
            gold = open(args.golden).read()
            if gold != out:
                print("um_seq: differs from " + args.golden, file=sys.stderr)
                sys.exit(1)
            print("um_seq: matches " + args.golden, file=sys.stderr)
        return
    ap.print_help()


if __name__ == "__main__":
    main()
