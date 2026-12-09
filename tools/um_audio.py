#!/usr/bin/env python3
# Umihara Kawase for the Casio Loopy
# Copyright (C) 2026 Derek Quenneville
# SPDX-License-Identifier: GPL-2.0-or-later
"""Convert Umihara Kawase's songs and sound effects for the Casio Loopy's
uPD937 synth: src/um_gen/um_audio.h (docs/audio-port.md).

    python tools/um_audio.py [ROM]                # write src/um_gen/um_audio.h
    python tools/um_audio.py --report             # ... and list what was dropped
    python tools/um_audio.py --check              # every song/effect through tools/sound/lps_model.py
    python tools/um_audio.py --samples            # the 28 BRR samples: the data behind instruments.toml
    python tools/um_audio.py --notes song05       # the mapped notes of one sequence
    python tools/um_audio.py --selftest           # SHA-1 of every generated table (test/golden/audio_port_sha1.txt)

Everything is read off the ROM through tools/um_seq.py (the SPC700
sequencer model) and tools/um_spc.py (the RAM image). The one hand-made
input is assets/audio/instruments.toml: which preset plays each sample.

Songs (command 2): one lps_song_t each. The SPC700 plays eight monophonic
tracks; the synth has four MIDI channels. Music gets 0, 1 and 3 (6, 4 and 4
notes), effects channel 2. A song's three most-played programs take the
three channels, the most polyphonic on channel 0 ([song.N] in the map can
name them instead); notes on any other program are dropped. Over a
channel's polyphony the oldest sounding note is released early. Notes fold
into 36..96 by octaves.

Timing is the driver's own: um_seq.Decoder runs the tempo accumulator tick
by tick (a tick is 2 ms: timer 0 target $10, $0FC6; a step each carry of
$0213 += $0212, $07DA-$07F6), and every event lands on tick x 2 ms. The loop
is found exactly: the step after which the whole sequencer state (every
voice's pointer, counters, flags, the tempo and group volume) repeats.

Effects (command 1): gestures on channel 2. The engine sounds one note at a
time there, so overlapping effect voices are cut at the next onset. A
gesture holds 16 notes and 2.04 s, so a longer effect is split into parts
the platform glue chains by their start times, and a looping effect (8)
names the part its loop restarts at. The request priority ($1A04, 80:8968)
is decided by the game's own translated code before command 1 is sent;
the driver never refuses a command 1 ($0E3D stops the playing effect), so
every gesture has the same priority.

Also generated: what the glue needs to answer $2143 exactly (docs/audio-
port.md): each song's and effect's tempo byte, tempo commands, loop steps,
the step at which the first effect voice ends ($0BDE clears status bit 0)
and the step at which a group has no voice left ($125E).

Dropped (the synth has no counterpart): velocity, voice and group volume,
pan, echo, vibrato, tremolo, portamento, ADSR, fine tune (rounded to the
nearest semitone), noise clock.
"""
import argparse
import hashlib
import json
import math
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(HERE)
sys.path.insert(0, HERE)
import um_seq  # noqa: E402
import um_spc  # noqa: E402

try:
    import tomllib
except ImportError:  # Python < 3.11
    import tomli as tomllib  # type: ignore

OUT = os.path.join(REPO, "src", "um_gen", "um_audio.h")
GOLDEN = os.path.join(REPO, "test", "golden", "audio_port_sha1.txt")
INST_TOML = os.path.join(REPO, "assets", "audio", "instruments.toml")
SOUND_TOOLS = os.path.join(HERE, "sound")
PROGRAMS_JSON = os.path.join(SOUND_TOOLS, "programs.json")

# The stamp the pre-commit hook refuses, in two pieces so this file does
# not carry it.
STAMP = ("/* " + "DO NOT" + " COMMIT: generated from the user's ROM by "
         "tools/um_audio.py\n * and assets/audio/instruments.toml "
         "(docs/audio-port.md). */\n")

NOTE_LO, NOTE_HI = 36, 96
PROG_COUNT = 110
KIT = 39
MUSIC_CHANNELS = (0, 1, 3)          # 6, 4, 4 notes in 4-channel mode
SFX_CHANNEL = 2
MUSIC_MASK = sum(1 << c for c in MUSIC_CHANNELS)
SFX_MASK = 1 << SFX_CHANNEL
RAW_VOICES = {0: 12, 1: 8, 2: 4, 3: 8}
SFX_TICK = 8                        # LPS_SFX_TICK_MS
SFX_MAX_PENDING = 16                # LPS_SFX_MAX_PENDING
TICK_MS = 2                         # timer 0 at 8000 Hz / $10 ($0FC6)
MAX_HOLD_MS = 20000
LAYERED_FALLBACK = {2, 6, 8, 31, 33, 44, 45, 64, 67, 88, 105, 109}
N_SONGS = 10
N_SFX = 26
SAMPLE_IDS = range(1, 29)
KIT_TAB = um_seq.KIT_TAB
INST_TAB_SONG = 0x1EE0

# Sequence commands the synth cannot voice, by the decoder's event names
# (docs/audio.md "Commands"): counted per sequence for --report.
DROPPED_KINDS = {
    "volume": "voice volume ($E6, $90-$9F)", "volume_slide": "volume slide ($E3)",
    "pan": "pan ($E0)", "pan_slide": "pan slide ($E2)",
    "echo_setup": "echo set-up ($C4)", "echo_on": "echo on ($C5)", "echo_off": "echo off ($C6)",
    "vibrato": "vibrato ($E8)", "vibrato_fade": "vibrato fade ($EA)",
    "tremolo": "tremolo ($EC)", "portamento": "portamento ($C8)",
    "fine_tune": "fine tune ($E1)", "adsr": "ADSR ($B0)", "dsp_write": "DSP write ($E7)",
    "voice_dsp": "voice DSP register ($B1-$B7)", "noise_on": "noise on ($C1)",
    "noise_clock": "noise note clock ($70-$8F)", "noise_slide": "noise slide ($E5)",
    "group_volume": "group volume ($F6)", "group_volume_fade": "group volume fade ($F7)",
}


class ConvError(Exception):
    pass


def fold(n):
    while n < NOTE_LO:
        n += 12
    while n > NOTE_HI:
        n -= 12
    return n


def rnd(x):
    return int(math.floor(x + 0.5))


def load_layered():
    if os.path.isfile(PROGRAMS_JSON):
        with open(PROGRAMS_JSON) as f:
            j = json.load(f)
        return {p["prog"] for p in j["programs"] if p.get("layered")}
    return set(LAYERED_FALLBACK)


def poly_cap(ch, prog, layered):
    return RAW_VOICES[ch] // (4 if prog in layered else 2)


# ---------------------------------------------------------------- decoding

class Run(um_seq.Decoder):
    """um_seq.Decoder driven step by step until the sequencer state
    repeats (the loop, exactly) or no voice is left."""

    def __init__(self, entry):
        name, image, hdr, pattab, group = entry
        super().__init__(image, hdr, pattab, group, name, 0)
        self.image = image
        self.hdr = hdr
        self.hdr_tempo = image[hdr]
        self.kind = "song" if name.startswith("song") else "sfx"
        self.num = int(name[len(self.kind):])

    def state(self):
        vs = tuple((vc.active, vc.ptr, vc.dur, vc.gate, vc.mode, vc.noise, vc.note,
                    vc.fine, vc.transpose, vc.inst, vc.vol, vc.vel, vc.pan,
                    vc.loop_ptr, vc.call_ret, vc.pat_ret, vc.counter, vc.rep_flag,
                    vc.rep_ptr, vc.rep_after, vc.vibrato, vc.porta, vc.dsp_pitch,
                    vc.sounding) for vc in self.voices)
        return (vs, self.tempo, self.tslide, self.gvol, self.vfade)

    def go(self, max_steps=300000):
        seen = {self.state(): 0}
        self.step_tick = {0: 0}
        self.loop = None            # (from_step, to_step): after `to` it runs as after `from`
        self.last_active_step = 0   # the step at which the last voice went inactive
        while self.step_no < max_steps:
            if not any(vc.active for vc in self.voices):
                break
            self.tick += 1
            self.acc += self.tempo >> 8
            if self.acc < 256:
                continue
            self.acc -= 256
            self.step_no += 1
            self.step()
            self.step_tick[self.step_no] = self.tick
            if not any(vc.active for vc in self.voices):
                self.last_active_step = self.step_no
                break
            st = self.state()
            if st in seen:
                self.loop = (seen[st], self.step_no)
                break
            seen[st] = self.step_no
        else:
            raise ConvError(f"{self.name}: no loop within {max_steps} steps")
        # the tick of the next step (the loop's end, or the stop)
        t, a = self.tick, self.acc
        while True:
            t += 1
            a += self.tempo >> 8
            if a >= 256:
                break
        self.next_tick = t
        if self.loop:
            self.loop_ms = self.step_tick[self.loop[0] + 1] * TICK_MS
            self.end_ms = self.next_tick * TICK_MS
        else:
            self.loop_ms = None
            self.end_ms = self.tick * TICK_MS
        # $125E: the step whose $0801 finds no active voice (the one after
        # the last voice ended; step 1 when the header enables none)
        if self.loop:
            self.stop_step = 0
        else:
            self.stop_step = self.last_active_step + 1 if self.events else 1
        ends = [s for s, _t, v, k, _x in self.events if k == "end"]
        self.first_end_step = ends[0] if ends else 0
        return self


def all_runs(d):
    runs = {}
    for e in um_seq.sequences(d):
        r = Run(e).go()
        runs[e[0]] = r
    return runs


def parse_fields(text):
    f = {"noise": False}
    for tok in text.split():
        if tok == "noise":
            f["noise"] = True
        elif "=" in tok:
            k, v = tok.split("=", 1)
            f[k] = v
    out = {"noise": f["noise"]}
    for k in ("n", "inst", "srcn", "vel", "vol", "pan", "dur", "gate", "drum"):
        if k in f:
            out[k] = int(f[k])
    out["pitch"] = int(f.get("pitch", "0"), 16)
    return out


def raw_notes(run):
    """Per voice, every sounding interval: dicts with on/off ticks and the
    decoder's fields. A legato (slur) starts a new interval."""
    open_, notes, adsr = {}, [], {}
    end_tick = run.end_ms // TICK_MS
    for step, tick, v, kind, text in run.events:
        if kind == "adsr":
            adsr[v] = text
            continue
        if kind not in ("on", "legato", "off", "end"):
            continue
        if v in open_:
            n = open_.pop(v)
            n["off_tick"] = tick
            notes.append(n)
        if kind in ("on", "legato"):
            f = parse_fields(text)
            f.update(on_tick=tick, step=step, voice=v, legato=(kind == "legato"),
                     adsr=adsr.get(v))
            open_[v] = f
    for n in open_.values():
        n["off_tick"] = end_tick
        notes.append(n)
    notes.sort(key=lambda n: (n["on_tick"], n["voice"]))
    return notes


def dropped_commands(run):
    c = {}
    for _s, _t, _v, k, _x in run.events:
        if k in DROPPED_KINDS:
            c[k] = c.get(k, 0) + 1
    return c


# ------------------------------------------------------------ the samples

def brr_decode(data, loop_byte=None, loops=0):
    """BRR (S-DSP) to 15-bit PCM; after the data, `loops` more passes of
    the loop with the filter history carried."""
    out = []
    p1 = p2 = 0

    def block(b):
        nonlocal p1, p2
        h = data[b]
        rng, flt = h >> 4, (h >> 2) & 3
        for i in range(16):
            byte = data[b + 1 + i // 2]
            nib = (byte >> 4) if i % 2 == 0 else byte & 15
            if nib >= 8:
                nib -= 16
            s = (nib << rng) >> 1 if rng <= 12 else (-2048 if nib < 0 else 0)
            if flt == 1:
                s += p1 + ((-p1) >> 4)
            elif flt == 2:
                s += (p1 << 1) + ((-(p1 * 3)) >> 5) - p2 + (p2 >> 4)
            elif flt == 3:
                s += (p1 << 1) + ((-(p1 * 13)) >> 6) - p2 + ((p2 * 3) >> 4)
            s = max(-32768, min(32767, s))
            s = ((s << 1) & 0xFFFF)
            s = (s - 0x10000 if s >= 0x8000 else s) >> 1
            p2, p1 = p1, s
            out.append(s)

    for b in range(0, len(data), 9):
        block(b)
    if loop_byte is not None and loop_byte < len(data):
        for _ in range(loops):
            for b in range(loop_byte, len(data), 9):
                block(b)
    return out


def sample_info(d, sid):
    bk = um_spc.Bank(d)
    s = um_spc.sample(bk, sid)
    ins = um_spc.instrument(bk, sid)
    data = s["data"]
    nblk = len(data) // 9
    loop_byte = s["loop"] - s["base"]
    loop_flag = bool(data[(nblk - 1) * 9] & 2)
    looped = loop_flag and loop_byte < len(data)
    return dict(id=sid, bytes=len(data), samples=nblk * 16, loop_byte=loop_byte,
                loop_flag=loop_flag, looped=looped, adsr1=ins[0], adsr2=ins[1],
                gain=ins[2], mult=(ins[3] << 8) | ins[4], data=data)


def analyse_sample(info):
    """Period (samples at the native 32 kHz), base (the MIDI note sounded at
    DSP pitch $1000), spectral centroid, envelope. numpy when present."""
    try:
        import numpy as np
    except ImportError:
        np = None
    data = info["data"]
    n = info["samples"]
    if info["looped"]:
        pcm = brr_decode(data, info["loop_byte"], loops=3)
        ls = info["samples"] - info["loop_byte"] // 9 * 16
        loop = pcm[-ls:]
    else:
        pcm = brr_decode(data)
        ls = 0
        loop = None
    res = dict(ls=ls, period=None, base=None, centroid=None, harm=None, peak_ms=None,
               decay_ms=None)
    # envelope: RMS over 8 ms (256 samples) windows of the one pass
    win = 256
    env = []
    for i in range(0, n, win):
        seg = pcm[i:i + win]
        env.append(math.sqrt(sum(x * x for x in seg) / max(1, len(seg))))
    if env and max(env) > 0:
        pk = max(env)
        pi = env.index(pk)
        res["peak_ms"] = pi * 8
        below = [i for i in range(pi, len(env)) if env[i] < pk * 0.1]
        res["decay_ms"] = (below[0] * 8) if below else None
        res["rms_end"] = env[-1] / pk
    if np is None:
        return res
    if loop is not None and ls >= 8:
        y = np.array(loop, dtype=np.float64)
        y = y - y.mean()
        e = float((y * y).sum())
        if e > 0:
            f = np.fft.rfft(y)
            ac = np.fft.irfft(np.abs(f) ** 2, n=ls) / e      # circular autocorrelation
            best = ls
            for lag in range(4, ls):
                if ac[lag] >= 0.9 and ac[lag] >= ac[lag - 1] and (lag + 1 >= ls or ac[lag] >= ac[lag + 1]):
                    best = lag
                    break
            # a loop holds a whole number of periods
            k = max(1, round(ls / best))
            period = ls / k
            res["period"] = period
            f0 = 32000.0 / period
            res["base"] = 69 + 12 * math.log2(f0 / 440.0)
            sp = np.abs(f) ** 2
            fr = np.arange(len(sp)) * 32000.0 / ls
            if sp.sum() > 0:
                res["centroid"] = float((sp * fr).sum() / sp.sum())
                res["harm"] = res["centroid"] / f0
    else:
        seg = np.array(pcm[:min(n, 4096)], dtype=np.float64)
        seg = seg - seg.mean()
        if len(seg) >= 256 and (seg * seg).sum() > 0:
            sp = np.abs(np.fft.rfft(seg * np.hanning(len(seg)))) ** 2
            fr = np.fft.rfftfreq(len(seg), 1 / 32000.0)
            res["centroid"] = float((sp * fr).sum() / sp.sum())
            # zero-crossing rate as a noisiness measure
            zc = int(np.count_nonzero(np.diff(np.signbit(seg))))
            res["zcr_hz"] = zc * 32000.0 / len(seg) / 2
    return res


# S-DSP envelope rates: samples per update at 32 kHz, index 0..31.
RATE = [0, 2048, 1536, 1280, 1024, 768, 640, 512, 384, 320, 256, 192, 160, 128, 96, 80,
        64, 48, 40, 32, 24, 20, 16, 12, 10, 8, 6, 5, 4, 3, 2, 1]


def adsr_desc(a1, a2):
    """ADSR1/ADSR2 as attack ms, decay rate, sustain level (of 8) and the
    sustain decay's time constant (256 updates: level x (1 - 1/256) each)."""
    ar, dr = a1 & 15, (a1 >> 4) & 7
    sl, sr = a2 >> 5, a2 & 31
    att = 0 if ar == 15 else RATE[ar * 2 + 1] * 64 / 32.0
    tau = "hold" if sr == 0 else f"tau {RATE[sr] * 256 / 32.0:.0f} ms"
    return f"A {att:.0f} ms, D{dr}, S {sl + 1}/8, {tau}"


def midi_of(pitch, base):
    p = pitch & 0x3FFF
    if p == 0:
        return None
    return base + 12 * math.log2(p / 4096.0)


def samples_report(d, runs):
    infos = {sid: sample_info(d, sid) for sid in SAMPLE_IDS}
    an = {sid: analyse_sample(infos[sid]) for sid in SAMPLE_IDS}
    # usage: melodic notes by $E4 and drum kit entries
    use = {sid: {"seqs": set(), "notes": 0, "drum": {}, "pitch": [], "dur": [],
                 "adsr": {}, "noise": 0} for sid in SAMPLE_IDS}
    for name, r in runs.items():
        for nt in raw_notes(r):
            if nt["pitch"] == 0 or nt["off_tick"] == nt["on_tick"]:
                continue
            u = use[nt["inst"]]
            u["seqs"].add(name)
            u["notes"] += 1
            if "drum" in nt:
                u["drum"][nt["drum"]] = u["drum"].get(nt["drum"], 0) + 1
            else:
                u["pitch"].append(nt["pitch"])
            if nt["noise"]:
                u["noise"] += 1
            u["dur"].append((nt["off_tick"] - nt["on_tick"]) * TICK_MS)
            if nt["adsr"]:
                u["adsr"][nt["adsr"]] = u["adsr"].get(nt["adsr"], 0) + 1
    print("id bytes loop(smp) ADSR  mult | period  base  centroid (x f0) | peak/decay ms | "
          "notes  range(MIDI)  mean ms | used by")
    for sid in SAMPLE_IDS:
        i, a, u = infos[sid], an[sid], use[sid]
        loop = f"{a['ls']:5d}" if i["looped"] else " shot"
        per = f"{a['period']:6.1f}" if a["period"] else "     -"
        base = f"{a['base']:5.1f}" if a["base"] is not None else "    -"
        cen = (f"{a['centroid']:6.0f}" if a["centroid"] else "     -") + \
              (f" ({a['harm']:4.1f})" if a.get("harm") else (f" zcr {a['zcr_hz']:5.0f}" if a.get("zcr_hz") else "       "))
        env = f"{a['peak_ms'] if a['peak_ms'] is not None else '-':>3}/{a['decay_ms'] if a['decay_ms'] is not None else '-':>4}"
        rng = "-"
        if u["pitch"] and a["base"] is not None:
            ms = [midi_of(p, a["base"]) for p in u["pitch"]]
            rng = f"{min(ms):5.1f}..{max(ms):5.1f}"
        elif u["pitch"]:
            ps = [p & 0x3FFF for p in u["pitch"]]
            rng = f"P {min(ps):04X}..{max(ps):04X}"
        md = f"{sum(u['dur']) / len(u['dur']):6.0f}" if u["dur"] else "     -"
        seqs = ",".join(sorted(s.replace("song0", "s").replace("song", "s").replace("sfx", "e")
                               for s in u["seqs"]))
        drums = (" drum " + ",".join(f"{k}x{v}" for k, v in sorted(u["drum"].items()))) if u["drum"] else ""
        adsr = (" adsr " + ",".join(f"{k.replace(' ', ':')}x{v}" for k, v in
                                      sorted(u["adsr"].items(), key=lambda kv: -kv[1])[:3])) if u["adsr"] else ""
        noise = f" noise x{u['noise']}" if u["noise"] else ""
        print(f"{sid:2d} {i['bytes']:5d} {loop} {i['adsr1']:02X}{i['adsr2']:02X} {i['mult']:04X} | "
              f"{per} {base} {cen} | {env} | {u['notes']:5d} {rng:>13} {md} | {seqs}{drums}{adsr}{noise}")
    print("\nbase (MIDI note at DSP pitch $1000) and envelopes: the record's, then the $B0 ones in use")
    for sid in SAMPLE_IDS:
        i, a, u = infos[sid], an[sid], use[sid]
        envs = [f"record {adsr_desc(i['adsr1'], i['adsr2'])}"]
        for k, c in sorted(u["adsr"].items(), key=lambda kv: -kv[1])[:3]:
            b1, b2 = (int(x, 16) for x in k.split())
            envs.append(f"$B0 {k} x{c}: {adsr_desc(b1 | 0x80, b2)}")
        b = f"{a['base']:.2f}" if a["base"] is not None else "-"
        print(f"{sid:2d} base {b:>6}  " + "; ".join(envs))
    return infos, an, use


# ------------------------------------------------------------ the map

class InstMap:
    def __init__(self, path=INST_TOML):
        if not os.path.isfile(path):
            raise ConvError(f"{path} missing")
        with open(path, "rb") as f:
            t = tomllib.load(f)
        self.path = path
        self.sample = {int(k): v for k, v in t.get("sample", {}).items()}
        self.drum = {int(k): v for k, v in t.get("drum", {}).items()}
        self.noise = t.get("noise")
        self.song = {int(k): v for k, v in t.get("song", {}).items()}
        for sid in SAMPLE_IDS:
            if sid not in self.sample:
                raise ConvError(f"{path}: sample.{sid} missing")
            e = self.sample[sid]
            kind = e.get("kind", "melodic")
            if kind not in ("melodic", "kit", "drop"):
                raise ConvError(f"{path}: sample.{sid}: kind {kind!r}")
            if kind == "melodic":
                if "program" not in e or "base" not in e:
                    raise ConvError(f"{path}: sample.{sid}: melodic needs program and base")
            if kind == "kit" and "key" not in e:
                raise ConvError(f"{path}: sample.{sid}: kit needs key")
            if "program" in e and not 0 <= int(e["program"]) < PROG_COUNT:
                raise ConvError(f"{path}: sample.{sid}: program {e['program']}")
            if not e.get("why"):
                raise ConvError(f"{path}: sample.{sid}: no why")

    def map(self, nt, sfx=False):
        """(program, note, reason) -- program None when dropped. For an
        effect, a sample's sfx_program / sfx_key (when given) replace its
        song mapping."""
        if nt["pitch"] == 0:
            return None, None, "pitch 0 (a silent placeholder note)"
        if nt.get("vol", 1) == 0:
            return None, None, "voice volume 0"
        if nt["noise"]:
            if not self.noise:
                return None, None, "noise note (no [noise] entry)"
            return int(self.noise.get("program", KIT)), int(self.noise["key"]), None
        if "drum" in nt:
            e = self.drum.get(nt["drum"])
            if e is None:
                raise ConvError(f"{self.path}: drum.{nt['drum']} missing")
            if e.get("kind") == "drop":
                return None, None, f"drum {nt['drum']} dropped by the map"
            return int(e.get("program", KIT)), int(e["key"]), None
        e = self.sample[nt["inst"]]
        kind = e.get("kind", "melodic")
        if sfx and "sfx_key" in e:
            return int(e.get("sfx_program", KIT)), int(e["sfx_key"]), None
        if sfx and "sfx_program" in e:
            e = dict(e, kind="melodic", program=e["sfx_program"])
            kind = "melodic"
        if kind == "drop":
            return None, None, f"sample {nt['inst']} dropped by the map"
        if kind == "kit":
            return int(e.get("program", KIT)), int(e["key"]), None
        m = midi_of(nt["pitch"], float(e["base"])) + int(e.get("transpose", 0))
        return int(e["program"]), fold(rnd(m)), None


def mapped_notes(run, imap, drops):
    """[(on_ms, off_ms, prog, note, voice, sample)] with legato slurs to the
    same mapped note merged; drops counted by reason."""
    out = []
    last = {}
    for nt in raw_notes(run):
        if nt["off_tick"] <= nt["on_tick"]:
            drops["zero length"] = drops.get("zero length", 0) + 1
            continue
        prog, note, why = imap.map(nt, sfx=(run.kind == "sfx"))
        if prog is None:
            drops[why] = drops.get(why, 0) + 1
            continue
        on, off = nt["on_tick"] * TICK_MS, nt["off_tick"] * TICK_MS
        v = nt["voice"]
        prev = last.get(v)
        if nt["legato"] and prev is not None and prev[1] == on and prev[2] == prog and prev[3] == note:
            prev[1] = off
            drops["slur to the same note (merged)"] = drops.get("slur to the same note (merged)", 0) + 1
            continue
        rec = [on, off, prog, note, v, nt["inst"]]
        out.append(rec)
        last[v] = rec
    out.sort(key=lambda r: (r[0], r[4]))
    return out


def split_at_loop(notes, loop_ms, end_ms):
    """Cut at the end; a note sounding across the loop start is split
    there, so every pass strikes it (the sequencer silences at the END)."""
    out = []
    for on, off, prog, note, v, sid in notes:
        if on >= end_ms:
            continue
        off = min(off, end_ms)
        if loop_ms is not None and on < loop_ms < off:
            out.append([on, loop_ms, prog, note, v, sid])
            out.append([loop_ms, off, prog, note, v, sid])
        else:
            out.append([on, off, prog, note, v, sid])
    out.sort(key=lambda r: (r[0], r[4]))
    return out


def max_simultaneous(spans):
    ev = sorted([(on, 1) for on, _ in spans] + [(off, -1) for _, off in spans],
                key=lambda e: (e[0], e[1]))
    cur = mx = 0
    for _t, dlt in ev:
        cur += dlt
        mx = max(mx, cur)
    return mx


# ------------------------------------------------------------ songs

def make_song(run, imap, layered, report):
    n = run.num
    drops = {}
    notes = mapped_notes(run, imap, drops)
    notes = split_at_loop(notes, run.loop_ms, run.end_ms)
    count, spans = {}, {}
    for on, off, prog, _note, _v, _s in notes:
        count[prog] = count.get(prog, 0) + 1
        spans.setdefault(prog, []).append((on, off))
    order = sorted(count, key=lambda p: (-count[p], p))
    override = imap.song.get(n, {}).get("channels")
    chan_of = {}
    if override:
        for ch_s, prog in override.items():
            ch = int(ch_s)
            if ch not in MUSIC_CHANNELS:
                raise ConvError(f"song.{n}.channels: {ch} is not a music channel")
            chan_of[int(prog)] = ch
    else:
        kept = order[:len(MUSIC_CHANNELS)]
        poly = {p: max_simultaneous(spans[p]) for p in kept}
        if kept:
            first = max(kept, key=lambda p: (poly[p], count[p], -p))
            chan_of[first] = MUSIC_CHANNELS[0]
            for p, ch in zip([p for p in kept if p != first], MUSIC_CHANNELS[1:]):
                chan_of[p] = ch
    dropped_prog = {p: count[p] for p in order if p not in chan_of}

    recs = []
    sounding = {ch: [] for ch in MUSIC_CHANNELS}
    stolen = unison = dropped_poly = 0
    for on, off, prog, note, _v, _s in notes:
        if prog not in chan_of:
            continue
        ch = chan_of[prog]
        cap = poly_cap(ch, prog, layered)
        live = [i for i in sounding[ch] if recs[i][1] > on]
        same = [i for i in live if recs[i][3] == note]
        if any(recs[i][0] >= on for i in same):
            unison += 1
            if off > max(recs[i][1] for i in same):
                for i in same:
                    recs[i][1] = off
            continue
        for i in same:
            recs[i][1] = on
        live = [i for i in live if recs[i][1] > on]
        full = False
        while len(live) >= cap:
            oldest = min(live, key=lambda i: (recs[i][0], i))
            if recs[oldest][0] >= on:
                full = True
                break
            recs[oldest][1] = on
            live.remove(oldest)
            stolen += 1
        if full:
            dropped_poly += 1
            continue
        recs.append([on, off, ch, note])
        live.append(len(recs) - 1)
        sounding[ch] = live

    evs = []
    for on, off, ch, note in recs:
        if off <= on:
            continue                    # stolen at its own onset: never sounded
        evs.append((on, 3, ch, "on", note))
        if run.loop_ms is None or off < run.end_ms:
            evs.append((off, 0, ch, "off", note))
        elif off >= run.end_ms and run.loop_ms is None:
            evs.append((off, 0, ch, "off", note))
    if run.loop_ms is not None:
        evs.append((run.loop_ms, 1, 0, "loop", 0))
    evs.sort(key=lambda e: (e[0], e[1], e[2], e[4]))
    end_ms = run.end_ms if run.loop_ms is not None else max([run.end_ms] + [e[0] for e in evs])
    evs.append((end_ms, 9, 0, "end", 0))
    prog_init = [0xFF] * 4
    for p, ch in chan_of.items():
        prog_init[ch] = p
    chmask = sum(1 << ch for ch in chan_of.values()) if recs else 0
    if not recs:
        prog_init = [0xFF] * 4
    total = len(notes)
    report.append(
        f"song {n:2d}: {total} notes -> {len(recs)} kept; channels "
        + (", ".join(f"{ch}=prog {p} ({count.get(p, 0)})" for p, ch in sorted(chan_of.items(), key=lambda kv: kv[1])) or "none")
        + (f"; dropped off-plan {sum(dropped_prog.values())} ("
           + ", ".join(f"prog {p}: {c}" for p, c in dropped_prog.items()) + ")" if dropped_prog else "")
        + f"; {stolen} released early over polyphony"
        + (f", {dropped_poly} dropped in full chords" if dropped_poly else "")
        + (f"; {unison} unison doublings merged" if unison else "")
        + "".join(f"; {c} {k}" for k, c in sorted(drops.items()))
        + f"; {end_ms / 1000:.2f} s"
        + (f", loop {run.loop_ms / 1000:.2f}-{run.end_ms / 1000:.2f} s (steps {run.loop[0] + 1}-{run.loop[1]})"
           if run.loop_ms is not None else ", no loop"))
    cmds = dropped_commands(run)
    if cmds:
        report.append("         not voiced: " + ", ".join(f"{DROPPED_KINDS[k]} x{c}" for k, c in sorted(cmds.items())))
    return {"num": n, "events": evs, "prog": prog_init, "chmask": chmask,
            "loops": run.loop_ms is not None, "end_ms": end_ms, "run": run,
            "kept": len(recs), "notes": total}


def encode_song(s):
    lines, raw = [], []
    t = 0
    loop_idx = 0xFFFF
    for ms, _rank, ch, kind, arg in s["events"]:
        target = int(ms)
        while target - t > 65535:
            lines.append("{65535,LPS_EV_MAKE(LPS_OP_META,0,LPS_META_NOP),0}")
            raw.append((65535, 3, 0, 3, 0))
            t += 65535
        dt = target - t
        t = target
        if kind == "on":
            lines.append(f"{{{dt},LPS_EV_MAKE(LPS_OP_NOTE,{ch},1),{arg}}}")
            raw.append((dt, 0, ch, 1, arg))
        elif kind == "off":
            lines.append(f"{{{dt},LPS_EV_MAKE(LPS_OP_NOTE,{ch},0),{arg}}}")
            raw.append((dt, 0, ch, 0, arg))
        elif kind == "loop":
            lines.append(f"{{{dt},LPS_EV_MAKE(LPS_OP_META,0,LPS_META_LOOP),0}}")
            raw.append((dt, 3, 0, 1, 0))
            loop_idx = len(lines)
        else:
            lines.append(f"{{{dt},LPS_EV_MAKE(LPS_OP_META,0,LPS_META_END),0}}")
            raw.append((dt, 3, 0, 0, 0))
    if s["loops"] and loop_idx >= len(lines) - 1:
        loop_idx = 0xFFFF
    return lines, loop_idx, raw


def check_song_static(s):
    bad = []
    open_ = {}
    for ms, _rank, ch, kind, arg in s["events"]:
        if kind == "on":
            if (ch, arg) in open_:
                bad.append(f"song {s['num']}: note {arg} ch {ch} struck again at {ms} ms without an off")
            open_[(ch, arg)] = ms
        elif kind == "off":
            on = open_.pop((ch, arg), None)
            if on is None:
                bad.append(f"song {s['num']}: off without an on: note {arg} ch {ch} at {ms} ms")
            elif ms - on > MAX_HOLD_MS:
                bad.append(f"song {s['num']}: note {arg} ch {ch} held {ms - on} ms from {on}")
        elif kind == "end":
            for (ch2, n2), on in open_.items():
                if not s["loops"]:
                    bad.append(f"song {s['num']}: note {n2} ch {ch2} still on at the end")
                elif ms - on > MAX_HOLD_MS:
                    bad.append(f"song {s['num']}: note {n2} ch {ch2} held into the loop end for {ms - on} ms")
    return bad


# ------------------------------------------------------------ effects

def make_effect(run, imap, layered, report):
    n = run.num
    drops = {}
    notes = mapped_notes(run, imap, drops)
    notes = split_at_loop(notes, run.loop_ms, run.end_ms)
    count = {}
    for _on, _off, prog, _nt, _v, _s in notes:
        count[prog] = count.get(prog, 0) + 1
    order = sorted(count, key=lambda p: (-count[p], p))
    prog = order[0] if order else None
    kept = [r for r in notes if r[2] == prog]
    off_prog = len(notes) - len(kept)
    # one note at a time: at one instant the longest wins; each note ends
    # by the next onset
    kept.sort(key=lambda r: (r[0], -(r[1] - r[0]), r[4]))
    mono, same_instant = [], 0
    for r in kept:
        if mono and mono[-1][0] == r[0]:
            same_instant += 1
            continue
        mono.append(list(r))
    cut = 0
    for i, r in enumerate(mono):
        if i + 1 < len(mono) and r[1] > mono[i + 1][0]:
            r[1] = mono[i + 1][0]
            cut += 1
    loop_ms, end_ms = run.loop_ms, run.end_ms
    if loop_ms is None and mono:
        end_ms = max(end_ms, max(r[1] for r in mono))
    parts = []          # dicts: base, steps [(at8, note, gate8)], dur8
    long_gate = 0

    def new_part(base):
        parts.append({"base": base, "steps": [], "dur8": 1})

    for r in mono:
        on, off, _p, note = r[0], r[1], r[2], r[3]
        if not parts:
            new_part(0 if loop_ms is None or on < loop_ms else loop_ms)
        p = parts[-1]
        need = False
        if loop_ms is not None and on >= loop_ms and p["base"] < loop_ms:
            need = True
            base = loop_ms
        elif len(p["steps"]) >= SFX_MAX_PENDING or rnd((on - p["base"]) / SFX_TICK) > 255:
            need = True
            base = on
        if need:
            new_part(base)
            p = parts[-1]
        at8 = rnd((on - p["base"]) / SFX_TICK)
        gate = off - on
        g8 = max(1, rnd(gate / SFX_TICK))
        if g8 > 255:
            g8 = 255
            long_gate += 1
        p["steps"].append((at8, note, g8))
        p["dur8"] = max(p["dur8"], min(255, at8 + g8))
    loop_part = None
    if loop_ms is not None and parts:
        cand = [i for i, p in enumerate(parts) if p["base"] >= loop_ms]
        loop_part = cand[0] if cand else None
    report.append(
        f"sfx  {n:2d}: {len(notes)} notes -> {sum(len(p['steps']) for p in parts)} on program {prog}"
        + (f" in {len(parts)} parts" if len(parts) > 1 else "")
        + (f"; dropped off-program {off_prog}" if off_prog else "")
        + (f"; {same_instant} simultaneous (one kept)" if same_instant else "")
        + (f"; {cut} cut by the next onset" if cut else "")
        + (f"; {long_gate} gates cut to 2.04 s" if long_gate else "")
        + "".join(f"; {c} {k}" for k, c in sorted(drops.items()))
        + f"; {end_ms} ms" + (f", loops from {loop_ms} ms" if loop_ms is not None else "")
        + f"; $2143 bit 0 clears at step {run.first_end_step or 'never'}")
    cmds = dropped_commands(run)
    if cmds:
        report.append("         not voiced: " + ", ".join(f"{DROPPED_KINDS[k]} x{c}" for k, c in sorted(cmds.items())))
    return {"num": n, "prog": prog, "parts": parts, "loop_part": loop_part,
            "loop_ms": loop_ms, "end_ms": end_ms, "run": run}


# ------------------------------------------------------------ status tables

def tempo_events(run):
    """The sequence's own tempo commands by step: ($FA, T) and ($F9, n, T).
    (The decoder also emits the slide's end as a 'tempo' of voice -1.)"""
    out = []
    for step, _t, v, kind, text in run.events:
        if v < 0:
            continue
        if kind == "tempo":
            out.append((step, 0xFA, int(text), 0))
        elif kind == "tempo_slide":
            f = dict(x.split("=") for x in text.split())
            out.append((step, 0xF9, int(f["steps"]), int(f["to"])))
    return out


# ------------------------------------------------------------ the header

def c_block(name, ctype, items, per=4):
    out = [f"static const {ctype} {name}[{max(1, len(items))}] = {{"]
    for i in range(0, len(items), per):
        out.append("\t" + ",".join(items[i:i + per]) + ",")
    if not items:
        out.append("\t{0},")
    out.append("};")
    return "\n".join(out) + "\n"


def build(d, imap, layered, report):
    runs = all_runs(d)
    songs = [make_song(runs[f"song{i:02d}"], imap, layered, report) for i in range(1, N_SONGS + 1)]
    effects = [make_effect(runs[f"sfx{i:02d}"], imap, layered, report) for i in range(1, N_SFX + 1)]
    for s in songs + [{"run": e["run"]} for e in effects]:
        r = s["run"]
        if r.kind == "sfx" and tempo_events(r):
            report.append(f"sfx {r.num}: tempo commands {tempo_events(r)}")
    parts = {}
    h = [STAMP, "#ifndef UM_AUDIO_H", "#define UM_AUDIO_H", "",
         "#include <stdint.h>", '#include "lps_seq.h"', '#include "lps_sfx.h"', "",
         "/* The channel plan every table assumes (LPS_PLAN_CUSTOM): music on 0, 1, 3;",
         " * effects on 2. */",
         f"#define UM_AUDIO_MUSIC_MASK 0x{MUSIC_MASK:02X}",
         f"#define UM_AUDIO_SFX_MASK 0x{SFX_MASK:02X}",
         f"#define UM_SONG_COUNT {N_SONGS}", f"#define UM_SFX_COUNT {N_SFX}", ""]
    h.append("/* A sequence's tempo command at a group step (for the $2143 model):\n"
             " * op $FA: tempo = a; op $F9: slide over a steps to b ($1798 slope). */\n"
             "typedef struct { uint16_t step; uint8_t op, a, b, pad; } um_tempo_ev_t;\n\n"
             "/* The SPC700 group state a sound implies (docs/audio-port.md \"Status\").\n"
             " * Steps count from 1, the first accumulator carry after the command.\n"
             " *   tempo      header tempo byte ($0202+g, $0E72)\n"
             " *   loop_from, loop_to  after step loop_to the group continues as after\n"
             " *              step loop_from (0, 0: no loop)\n"
             " *   busy_step  the step at which the first voice ends: $0BD4 clears\n"
             " *              status bit 0 (effects) or 1 (music); 0 = never\n"
             " *   stop_step  the step at which $0801 finds no active voice and\n"
             " *              $125E clears $0D/$0E (the group stops); 0 = never */\n"
             "typedef struct {\n\tconst um_tempo_ev_t *tempo_ev;\n\tuint8_t n_tempo_ev, tempo;\n"
             "\tuint16_t loop_from, loop_to, busy_step, stop_step;\n} um_spc_group_t;\n\n"
             "/* An effect: gestures first_part .. first_part+n_parts-1 of um_sfx_bank,\n"
             " * each started part_ms[] after the command; at end_ms a looping effect\n"
             " * goes back to loop_part as if at loop_ms (0xFF: no loop). n_parts 0:\n"
             " * nothing to play (effect 26 stops effects). */\n"
             "typedef struct {\n\tuint8_t first_part, n_parts, loop_part, pad;\n"
             "\tuint16_t loop_ms, end_ms;\n} um_sfx_t;\n")
    # songs
    song_inits = ["\t{ um_song_stop_ev, 1, 0xFFFF, { 0xFF, 0xFF, 0xFF, 0xFF }, 0x00, 0, 0 },  /* 0: command 2 parameter 0 */"]
    h.append("static const lps_ev_t um_song_stop_ev[1] = { {0,LPS_EV_MAKE(LPS_OP_META,0,LPS_META_END),0} };\n")
    for s in songs:
        lines, loop_idx, _raw = encode_song(s)
        name = f"um_song_ev_{s['num']:02d}"
        text = c_block(name, "lps_ev_t", lines)
        flags = "LPS_SONG_LOOPS" if s["loops"] and loop_idx != 0xFFFF else "0"
        init = (f"{{ {name}, {len(lines)}, {loop_idx}, {{ {', '.join(str(p) for p in s['prog'])} }}, "
                f"0x{s['chmask']:02X}, {flags}, 0 }}")
        parts[f"song{s['num']:02d}"] = text + init
        h.append(f"/* song {s['num']}: {s['kept']} notes */")
        h.append(text)
        song_inits.append(f"\t{init},")
    h.append(f"static const lps_song_t um_song[UM_SONG_COUNT + 1] = {{")
    h += song_inits
    h.append("};\n")
    # effect bank
    notes, gest, progsets, part_ms, sfx_rows = [], [], [], [], []
    sfx_rows.append("\t{ 0, 0, 0xFF, 0, 0, 0 },  /* 0: unused */")
    for e in effects:
        first = len(gest)
        for p in e["parts"]:
            ps = (e["prog"], 0xFF, 0xFF, 0xFF)
            if ps not in progsets:
                progsets.append(ps)
            nfirst = len(notes)
            for at8, note, g8 in p["steps"]:
                notes.append(f"{{{at8},LPS_SFXNOTE_MAKE(LPS_SFXOP_NOTE,0),{note},{g8}}}")
            gest.append(f"\t{{ {nfirst}, {len(p['steps'])}, LPS_PRI_UI, UM_AUDIO_SFX_MASK, "
                        f"{progsets.index(ps)}, LPS_SFX_F_CLEAR, {p['dur8']} }},  /* effect {e['num']} */")
            part_ms.append(str(p["base"]))
        lp = 0xFF if e["loop_part"] is None else e["loop_part"]
        sfx_rows.append(f"\t{{ {first}, {len(e['parts'])}, 0x{lp:02X}, 0, "
                        f"{e['loop_ms'] or 0}, {e['end_ms']} }},  /* {e['num']} */")
    bank = [c_block("um_sfx_notes", "lps_sfxnote_t", notes)]
    bank.append(f"static const lps_gesture_t um_sfx_gestures[{max(1, len(gest))}] = {{")
    bank += gest or ["\t{0},"]
    bank.append("};")
    ps = progsets or [(0xFF, 0xFF, 0xFF, 0xFF)]
    bank.append(f"static const uint8_t um_sfx_progsets[{len(ps) * 4}] = {{ "
                + ", ".join(", ".join(str(x) for x in p) for p in ps) + " };")
    bank.append(f"static const lps_sfxbank_t um_sfx_bank = {{ um_sfx_notes, {len(notes)}, "
                f"um_sfx_gestures, {len(gest)}, um_sfx_progsets, {len(ps)}, 0 }};")
    bank.append(f"static const uint16_t um_sfx_part_ms[{max(1, len(part_ms))}] = {{ "
                + ", ".join(part_ms or ["0"]) + " };")
    bank.append("static const um_sfx_t um_sfx[UM_SFX_COUNT + 1] = {")
    bank += sfx_rows
    bank.append("};\n")
    bank_text = "\n".join(bank)
    parts["sfx_bank"] = bank_text
    h.append(bank_text)
    # status tables
    st = []
    rows_song = ["\t{ 0, 0, 0, 0, 0, 0, 1 },  /* 0: no song ($0EC1 then no voice) */"]
    for s in songs:
        r = s["run"]
        te = tempo_events(r)
        nm = "0"
        if te:
            nm = f"um_song_tempo_{r.num:02d}"
            st.append(c_block(nm, "um_tempo_ev_t", [f"{{{a},0x{b:02X},{c},{dd},0}}" for a, b, c, dd in te]))
        lf, lt = r.loop if r.loop else (0, 0)
        rows_song.append(f"\t{{ {nm}, {len(te)}, {r.hdr_tempo}, {lf}, {lt}, {r.first_end_step}, {r.stop_step} }},  /* song {r.num} */")
    rows_sfx = ["\t{ 0, 0, 0, 0, 0, 0, 0 },  /* 0: unused */"]
    for e in effects:
        r = e["run"]
        te = tempo_events(r)
        nm = "0"
        if te:
            nm = f"um_sfx_tempo_{r.num:02d}"
            st.append(c_block(nm, "um_tempo_ev_t", [f"{{{a},0x{b:02X},{c},{dd},0}}" for a, b, c, dd in te]))
        lf, lt = r.loop if r.loop else (0, 0)
        rows_sfx.append(f"\t{{ {nm}, {len(te)}, {r.hdr_tempo}, {lf}, {lt}, {r.first_end_step}, {r.stop_step} }},  /* effect {r.num} */")
    st.append("static const um_spc_group_t um_song_spc[UM_SONG_COUNT + 1] = {")
    st += rows_song
    st.append("};")
    st.append("static const um_spc_group_t um_sfx_spc[UM_SFX_COUNT + 1] = {")
    st += rows_sfx
    st.append("};\n")
    st_text = "\n".join(st)
    parts["spc_status"] = st_text
    h.append(st_text)
    h.append("#endif /* UM_AUDIO_H */")
    return "\n".join(h) + "\n", songs, effects, parts


def sha1(t):
    return hashlib.sha1(t.encode("ascii")).hexdigest()


# ------------------------------------------------------------ the driver model

class VoiceModel:
    """lps_voice.c."""

    def __init__(self, music_mask, sfx_mask):
        self.music_mask, self.sfx_mask = music_mask, sfx_mask
        self.prio = [0] * 4
        self.remain = [0] * 4
        self.refused = 0

    def claim(self, chmask, prio, hold_ms):
        chmask &= 0x0F
        if not chmask:
            return 0
        if chmask & ~self.sfx_mask:
            self.refused += 1
            return 0
        for ch in range(4):
            if chmask & (1 << ch) and self.remain[ch] and self.prio[ch] > prio:
                self.refused += 1
                return 0
        for ch in range(4):
            if chmask & (1 << ch):
                self.prio[ch] = prio
                self.remain[ch] = max(self.remain[ch], hold_ms)
        return 1

    def release(self, chmask):
        for ch in range(4):
            if chmask & (1 << ch):
                self.prio[ch] = 0
                self.remain[ch] = 0

    def tick(self, ms):
        for ch in range(4):
            if not self.remain[ch]:
                continue
            if self.remain[ch] <= ms:
                self.remain[ch] = 0
                self.prio[ch] = 0
            else:
                self.remain[ch] -= ms


class SfxModel:
    """lps_sfx.c, with the bank as Python lists."""

    def __init__(self, midi, voice, gestures, notes, progsets):
        self.m, self.v = midi, voice
        self.gestures, self.notes, self.progsets = gestures, notes, progsets
        self.pending = []
        self.voice = [{"note": 0, "sounding": 0, "release": 0} for _ in range(4)]
        self.now = 0
        self.accum = 0
        self.refused = 0

    def _resolve(self, mask, index):
        for ch in range(4):
            if not mask & (1 << ch):
                continue
            if not index:
                return ch
            index -= 1
        return 0xFF

    def silence(self):
        self.pending = []
        for ch in range(4):
            if self.v.sfx_mask & (1 << ch):
                self.m.program(ch, 0x7F)
                self.voice[ch]["sounding"] = 0
        self.v.release(self.v.sfx_mask)

    def play(self, gid):
        first, count, prio, chmask, psi, flags, dur8 = self.gestures[gid]
        if not count:
            return 0
        n = bin(chmask).count("1")
        got = 0
        for ch in range(4):
            if n and self.v.sfx_mask & (1 << ch):
                got |= 1 << ch
                n -= 1
        if n:
            self.refused += 1
            return 0
        if len(self.pending) + count > SFX_MAX_PENDING:
            self.refused += 1
            return 0
        if not self.v.claim(got, prio, dur8 * SFX_TICK + SFX_TICK):
            return 0
        ps = self.progsets[psi]
        for slot in range(4):
            ch = self._resolve(got, slot)
            if ch == 0xFF:
                break
            prog = ps[slot]
            if prog != 0xFF:
                self._force(ch, prog)
            elif flags & 1:
                self._force(ch, 0x7F)
            self.voice[ch]["sounding"] = 0
        for i in range(count):
            at8, op, arg, g8 = self.notes[first + i]
            self.pending.append([(self.now + 1 + at8) & 0xFFFF, self._resolve(got, 0), op, arg, g8])
        return 1

    def _force(self, ch, prog):
        # LPS_ProgramForce: LPS_Program without the redundancy check
        m = self.m
        if m.free() < 8:        # Q_MIN_FOR_NOTEON
            return 0
        m._put(0xC0 | ch)
        m._put(prog & 0x7F)
        m.running_status = 0
        m.sounding[ch].clear()
        m.cur_prog[ch] = 0xFF if (prog & 0x7F) >= 0x7F else prog & 0x7F
        m._note_used()
        return 1

    def _release(self, ch):
        if not self.voice[ch]["sounding"]:
            return
        self.m.note_off(ch, self.voice[ch]["note"])
        self.voice[ch]["sounding"] = 0

    def tick(self, ms):
        self.accum += ms
        if self.accum < SFX_TICK:
            return
        self.accum -= SFX_TICK
        self.now = (self.now + 1) & 0xFFFF
        for ch in range(4):
            vc = self.voice[ch]
            if vc["sounding"] and vc["release"] and ((self.now - vc["release"]) & 0xFFFF) < 0x8000:
                self._release(ch)
        i = 0
        while i < len(self.pending):
            p = self.pending[i]
            if ((self.now - p[0]) & 0xFFFF) >= 0x8000:
                i += 1
                continue
            _t, ch, op, arg, g8 = p
            if ch != 0xFF and op == 0:
                self._release(ch)
                self.m.note_on(ch, arg)
                self.voice[ch].update(note=arg, sounding=1,
                                      release=((self.now + g8) & 0xFFFF) if g8 else 0)
            last = self.pending.pop()
            if i < len(self.pending):
                self.pending[i] = last


class Glue:
    """The command-1 handling docs/audio-port.md specifies: silence, then
    the effect's parts at their start times, looping where it loops."""

    def __init__(self, sfx, table, part_ms):
        self.sfx, self.table, self.part_ms = sfx, table, part_ms
        self.cur = None

    def command1(self, n):
        self.sfx.silence()
        first, count, loop_part, loop_ms, end_ms = self.table[n]
        self.cur = [n, 0, first] if count else None     # effect, t_ms, next part

    def tick(self, ms):
        if self.cur is None:
            return
        n, t, nxt = self.cur
        first, count, loop_part, loop_ms, end_ms = self.table[n]
        while nxt < first + count and t >= self.part_ms[nxt]:
            self.sfx.play(nxt)
            nxt += 1
        t += ms
        if loop_part != 0xFF and t >= end_ms:
            t -= end_ms - loop_ms
            nxt = first + loop_part
        elif loop_part == 0xFF and nxt >= first + count:
            self.cur = None
            return
        self.cur = [n, t, nxt]


def bank_lists(effects):
    gestures, notes, progsets, part_ms, table = [], [], [], [], {}
    for e in effects:
        first = len(gestures)
        for p in e["parts"]:
            ps = (e["prog"], 0xFF, 0xFF, 0xFF)
            if ps not in progsets:
                progsets.append(ps)
            nf = len(notes)
            for at8, note, g8 in p["steps"]:
                notes.append((at8, 0, note, g8))
            gestures.append((nf, len(p["steps"]), 2, SFX_MASK, progsets.index(ps), 1, p["dur8"]))
            part_ms.append(p["base"])
        lp = 0xFF if e["loop_part"] is None else e["loop_part"]
        table[e["num"]] = (first, len(e["parts"]), lp, e["loop_ms"] or 0, e["end_ms"])
    return gestures, notes, progsets, part_ms, table


def model_song(M, s):
    _lines, loop_idx, raw = encode_song(s)
    evs = [M.ev(dt, op, ch, low, arg) for dt, op, ch, low, arg in raw]
    return {"evs": evs, "n": len(evs), "loop": loop_idx, "prog": s["prog"],
            "chmask": s["chmask"], "flags": M.SONG_LOOPS if (s["loops"] and loop_idx != 0xFFFF) else 0}


def rig(M, effects):
    wire = []
    midi = M.Midi(lambda t, b: wire.append((t, b)))
    seq = M.Seq(midi)
    voice = VoiceModel(MUSIC_MASK, SFX_MASK)
    g, n, ps, pm, table = bank_lists(effects)
    sfx = SfxModel(midi, voice, g, n, ps)
    glue = Glue(sfx, table, pm)
    return wire, midi, seq, voice, sfx, glue


def check(songs, effects):
    sys.path.insert(0, SOUND_TOOLS)
    import lps_model as M
    bad = []
    for s in songs:
        bad += check_song_static(s)
    worst = 0.0
    print("songs alone (1.8 passes when looping, then LPS_MusicStop):")
    for s in songs:
        wire, midi, seq, voice, sfx, glue = rig(M, effects)
        seq.play(model_song(M, s))
        end = int(s["end_ms"] * (1.8 if s["loops"] else 1.0)) + 500
        now = 0
        while now < end:
            voice.tick(TICK_MS)
            seq.tick(TICK_MS)
            sfx.tick(TICK_MS)
            midi.tx_tick(now)
            now += TICK_MS
        seq.stop()
        for _ in range(200):
            midi.tx_tick(now)
            now += TICK_MS
        still = sum(len(x) for x in midi.sounding)
        span = now / 1000.0
        rate = len(wire) / span
        worst = max(worst, rate)
        line = (f"  song {s['num']:2d}: {len(wire):6d} bytes over {span:6.1f} s ({rate:4.0f}/s), "
                f"queue high-water {midi.high_water:2d}, dropped on {midi.dropped_on} off {midi.dropped_off}, "
                f"sounding after stop {still}")
        if midi.dropped_off or still:
            line += "   <-- FAIL"
            bad.append(f"song {s['num']}: dropped offs {midi.dropped_off}, sounding after stop {still}")
        if rate > 450 * M.TX_PER_TICK:
            line += "   <-- over the wire budget"
            bad.append(f"song {s['num']}: {rate:.0f} bytes/s")
        print(line)
    print(f"  worst song {worst:.0f} bytes/s of the {500 * M.TX_PER_TICK}/s the driver sends")
    print("songs thinned throughout (the pause's half volume, LPS_MusicThin, decision A4):")
    for s in songs:
        wire, midi, seq, voice, sfx, glue = rig(M, effects)
        ons = [0]
        base_on = midi.note_on

        def count_on(ch, note, *rest, _b=base_on, _n=ons):
            _n[0] += 1
            return _b(ch, note, *rest)
        midi.note_on = count_on
        seq.play(model_song(M, s))
        seq.set_thin(1)
        end = int(s["end_ms"]) + 500
        now = 0
        while now < end:
            voice.tick(TICK_MS)
            seq.tick(TICK_MS)
            sfx.tick(TICK_MS)
            midi.tx_tick(now)
            now += TICK_MS
        seq.stop()
        for _ in range(200):
            midi.tx_tick(now)
            now += TICK_MS
        still = sum(len(x) for x in midi.sounding)
        line = f"  song {s['num']:2d}: {ons[0]:5d} note-ons kept, dropped off {midi.dropped_off}, sounding after stop {still}"
        if midi.dropped_off or still:
            line += "   <-- FAIL"
            bad.append(f"song {s['num']} thinned: dropped offs {midi.dropped_off}, sounding after stop {still}")
        print(line)
    print("effects alone (command 1, then the chained parts; 2 passes when looping):")
    for e in effects:
        wire, midi, seq, voice, sfx, glue = rig(M, effects)
        glue.command1(e["num"])
        length = e["end_ms"] * (2 if e["loop_ms"] is not None else 1)
        now = 0
        mid_sounding = 0
        while now < length + 600:
            voice.tick(TICK_MS)
            seq.tick(TICK_MS)
            glue.tick(TICK_MS)
            sfx.tick(TICK_MS)
            midi.tx_tick(now)
            now += TICK_MS
            if e["loop_ms"] is None and now > length + 400:
                mid_sounding = max(mid_sounding, len(midi.sounding[SFX_CHANNEL]))
        sfx.silence()
        for _ in range(100):
            midi.tx_tick(now)
            now += TICK_MS
        still = sum(len(x) for x in midi.sounding)
        line = (f"  sfx {e['num']:2d}: {len(wire):4d} bytes, high-water {midi.high_water:2d}, "
                f"dropped on {midi.dropped_on} off {midi.dropped_off}, refused {sfx.refused + voice.refused}, "
                f"left sounding after its end {mid_sounding}, after silence {still}")
        if midi.dropped_off or still or mid_sounding or sfx.refused or voice.refused:
            line += "   <-- FAIL"
            bad.append(f"sfx {e['num']}: offs {midi.dropped_off}, stuck {mid_sounding}/{still}, "
                       f"refused {sfx.refused + voice.refused}")
        print(line)
    print("songs under effects (a command 1 every 250 ms, effects 1..25 in turn):")
    for s in songs:
        wire, midi, seq, voice, sfx, glue = rig(M, effects)
        seq.play(model_song(M, s))
        end = int(s["end_ms"]) + 500
        now, k = 0, 0
        while now < end:
            if now % 250 == 0:
                glue.command1(k % 25 + 1)
                k += 1
            voice.tick(TICK_MS)
            seq.tick(TICK_MS)
            glue.tick(TICK_MS)
            sfx.tick(TICK_MS)
            midi.tx_tick(now)
            now += TICK_MS
        seq.stop()
        sfx.silence()
        for _ in range(300):
            midi.tx_tick(now)
            now += TICK_MS
        still = sum(len(x) for x in midi.sounding)
        rate = len(wire) / (now / 1000.0)
        line = (f"  song {s['num']:2d}: {rate:4.0f} bytes/s, high-water {midi.high_water:2d}, "
                f"dropped on {midi.dropped_on} off {midi.dropped_off}, sounding after stop {still}")
        if midi.dropped_off or still:
            line += "   <-- FAIL"
            bad.append(f"song {s['num']} under effects: offs {midi.dropped_off}, sounding {still}")
        print(line)
    return bad


# ------------------------------------------------------------ main

def main(argv):
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("rom", nargs="?")
    ap.add_argument("-o", "--out", default=OUT)
    ap.add_argument("--no-write", action="store_true")
    ap.add_argument("--report", action="store_true")
    ap.add_argument("--check", action="store_true")
    ap.add_argument("--samples", action="store_true")
    ap.add_argument("--notes")
    ap.add_argument("--selftest", action="store_true")
    ap.add_argument("--golden", default=GOLDEN)
    a = ap.parse_args(argv)
    d = um_spc.load_rom(a.rom)
    try:
        if a.samples:
            samples_report(d, all_runs(d))
            return 0
        imap = InstMap()
        layered = load_layered()
        if a.notes:
            e = um_seq.find(um_seq.sequences(d), a.notes)
            r = Run(e).go()
            drops = {}
            for rec in mapped_notes(r, imap, drops):
                print(f"{rec[0]:7d} {rec[1]:7d} prog {rec[2]:3d} note {rec[3]:2d} v{rec[4]} sample {rec[5]}")
            print(drops, "loop", r.loop, r.loop_ms, r.end_ms)
            return 0
        report = []
        text, songs, effects, parts = build(d, imap, layered, report)
    except ConvError as e:
        print(f"um_audio: {e}", file=sys.stderr)
        return 1
    rc = 0
    if a.report:
        print("\n".join(report))
    if a.check:
        bad = check(songs, effects)
        if bad:
            print("\n".join(bad))
            print(f"check FAILED ({len(bad)} problems)")
            rc = 1
        else:
            print(f"check ok: {len(songs)} songs, {len(effects)} effects")
    if a.selftest:
        lines = [f"{sha1(t)}  {name}" for name, t in parts.items()]
        out = "\n".join(lines) + "\n"
        sys.stdout.write(out)
        if os.path.exists(a.golden):
            if open(a.golden).read() != out:
                print("um_audio: differs from " + a.golden, file=sys.stderr)
                rc = 1
            else:
                print("um_audio: matches " + a.golden, file=sys.stderr)
        else:
            os.makedirs(os.path.dirname(os.path.abspath(a.golden)), exist_ok=True)
            with open(a.golden, "w", newline="\n") as fh:
                fh.write(out)
            print("um_audio: wrote " + a.golden, file=sys.stderr)
    if not a.no_write:
        os.makedirs(os.path.dirname(os.path.abspath(a.out)), exist_ok=True)
        with open(a.out, "w", newline="\n") as fh:
            fh.write(text)
        n_ev = sum(len(encode_song(s)[0]) for s in songs)
        n_parts = sum(len(e["parts"]) for e in effects)
        print(f"um_audio: {len(songs)} songs ({n_ev} events), {len(effects)} effects "
              f"({n_parts} gestures) -> {os.path.relpath(a.out, REPO)}", file=sys.stderr)
    return rc


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
