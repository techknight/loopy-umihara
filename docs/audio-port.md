# Audio on the Loopy

How the original's music and effects reach the Loopy's uPD937 synth, and
what the platform glue must do so the translated 65816 code behaves
exactly. The driver itself is in docs/audio.md; this document only cites
it.

Tools and data:

- `tools/um_audio.py` writes `src/um_gen/um_audio.h` (stamped, never
  committed) from the ROM and `assets/audio/instruments.toml`. `--report`
  lists what each song and effect loses, `--check` plays everything through
  `tools/sound/lps_model.py`, `--samples` prints the sample analysis the map
  is built from, `--notes songNN` the mapped notes, `--selftest` the SHA-1 of
  every generated table (`test/golden/audio_port_sha1.txt`).
- `assets/audio/instruments.toml`: the one hand-made input, which preset
  or kit key plays each of the 28 samples and each drum kit entry, with the
  reasoning.

## Conversion rules

### What is read

Every sequence goes through `um_seq.Decoder`, the step model of the SPC700
sequencer verified against Mesen (docs/audio.md "Verification"). The tool
drives it tick by tick: one tick is 2 ms (timer 0 target `$10`, `$0FC6`);
each tick the group adds its tempo byte to its accumulator and a carry is
one step (`$07C2-$07F6`). Every event lands at tick x 2 ms, so the Loopy
stream keeps the driver's own step jitter. The accumulator starts at 0
(the driver never resets it, `$07C5`: its real phase is unknown and worth
at most one step).

**Loops are found exactly.** After every step the whole sequencer state
is compared with every earlier one: each voice's pointer, duration and gate
counters, mode, counters, repeat and call state, instrument, transpose, fine
tune, volume, the tempo and its slide, the group volume and its fade. The
first repeat, after step *to* equal to after step *from*, makes the song loop
from step *from*+1 to step *to*+1. The loop marker goes at the first of
those steps' tick, the END at the second's.

### Notes

A voice's key-on (`on`) or slur (`legato`, a pitch change without a key-on,
`$0D41`) starts a note; the next key-on, slur, key-off or end on that voice
ends it. A slur to the same mapped note extends it. Dropped:

- notes of pitch 0: the songs open every voice with note 0 (the header
  set-up), which the DSP cannot sound;
- notes of zero length (keyed off in the step they start);
- notes on voice volume 0 (none occur).

The sounded note of a melodic sample is

    base + 12 log2((DSP pitch & $3FFF) / $1000) + transpose

rounded to the nearest semitone and folded into 36..96 by octaves. The DSP
pitch is the decoder's (`$0CA6`: note, transposes, fine tune and the
instrument's multiplier all included); `base` is the MIDI note the sample
sounds at its native rate, from the period of its loop (the map quotes the
measurement). Drums (pattern mode, `$0BF6`) play the kit key of their kit
entry; a sample mapped `kind = "kit"` plays its key whatever the pitch.

Nothing below reaches the synth, and `--report` counts each per sequence:
velocity and voice volume (`$90-$9F`, `$E6`, `$E3`), group volume (`$F6`,
`$F7`), pan (`$E0`, `$E2`), echo (`$C4-$C6`), vibrato (`$E8-$EA`), tremolo
(`$EC`), portamento (`$C8`), ADSR (`$B0`), fine tune beyond the rounding
(`$E1`), noise (`$C1`, `$70-$8F`; no sequence uses it), DSP writes (`$E7`,
`$B1-$B7`). The synth has binary velocity, no channel volume, no pan, and
bend is not used.

### Songs

- Channels 0, 1, 3 (6, 4, 4 notes; `UM_AUDIO_MUSIC_MASK`), effects on 2.
  Initialise the library with `LPS_PLAN_CUSTOM` and these masks.
- A song's programs are ranked by note count; the top three are kept, the
  most polyphonic of them on channel 0 (ties: count, then the lower
  program). Notes on other programs are dropped. `[song.N] channels` in the
  map overrides the plan; no song uses it.
- Polyphony (a layered preset halves it): a note struck while the channel is
  full releases the oldest sounding note at that instant; a chord struck at
  one instant that overflows loses its newest members. The same note already
  sounding on the channel is released first (a retrigger), and two voices
  striking the same note at the same instant sound once (a unison).
- A note sounding across the loop start is split there, so every pass
  strikes it; notes are cut at the loop end, where the sequencer silences its
  channels and re-sends the programs (`lps_seq.c` META_END).
- Event stream: `lps_ev_t`, delta ms; at one instant offs come before the loop
  marker, the marker before ons. `loop_event` is the event after the marker
  (its `dt` is measured from the loop point, which is what `rewind_to`
  assumes).
- `um_song[0]` is an empty song: command 2 parameter 0 (below). Songs 9 and
  10 have no voice enabled and convert to the same.

### Effects

- One gesture program per effect: the most-played mapped program of its
  notes (sample 28's noise on the kit, say, beats one synth note); notes on
  other programs are dropped. A sample's `sfx_program` / `sfx_key` apply in
  effects only.
- `lps_sfx.c` sounds one note per channel (a new NOTE releases the last), so
  effect voices are merged into one line: at one instant the longest note
  wins, and each note ends by the next onset.
- A gesture carries at most 16 notes (`LPS_SFX_MAX_PENDING`) with onsets
  under 2.04 s (`at8`, 8 ms units), so a longer effect is cut into parts
  started by the glue at `um_sfx_part_ms[]`. Effect 8 (51 notes, 4.6 s) has
  four parts, effect 19 two. No effect loops: effect 8's two voices both end
  at step 262 (the "loop" `um_seq.py` reports is a repeat that runs out).
- Every gesture has `LPS_PRI_UI` and `LPS_SFX_F_CLEAR`: equal priorities,
  because the driver never refuses a command 1 (`$0E3D` stops the playing
  effect and starts the new one). The request priority lives on the 65816
  side (80:8968, `$1A04`) and is exact once `$2143` bit 0 is (below).

## Per-song plans and what they lose

The map groups the samples by role (instruments.toml explains why): the kit
for the drums, program 1 for the bass (an octave up) with the accompaniment,
program 90 for the melody and counter-melodies. Every song lands on those
three programs, so nothing is dropped off-plan. From `--report`:

| Song | Ch 0 (6) | Ch 1 (4) | Ch 3 (4) | Notes kept | Lost | Length, loop |
|---|---|---|---|---|---|---|
| 1 | 1 (930) | kit (437) | 90 (304) | 1634 of 1671 | 37 unisons | 99.8 s, loop 7.9-99.8 s (steps 416-5263) |
| 2 | 1 (886) | kit (244) | 90 (236) | 1351 of 1366 | 15 unisons | 98.9 s, loop 14.6-98.9 s (801-5408) |
| 3 | 1 (40) | 90 (28) | - | 51 of 68 | 17 unisons; 3 released early | 11.2 s, loop 8.8-11.2 s (410-505) |
| 4 | 1 (839) | kit (455) | 90 (334) | 1605 of 1628 | 23 unisons; 7 released early | 99.3 s, loop 13.3-99.3 s (729-5432) |
| 5 | 1 (223) | 90 (85) | kit (74) | 373 of 382 | 9 unisons | 23.6 s, loop 21.7-23.6 s (1058-1153) |
| 6 | 90 (498) | 1 (1101) | kit (803) | 2289 of 2402 | 113 unisons | 122.6 s, loop 49.8-122.6 s (2624-6463) |
| 7 | 1 (806) | kit (591) | 90 (380) | 1690 of 1777 | 87 unisons | 116.3 s, loop 46.5-116.3 s (2816-7039) |
| 8 | 1 (1359) | kit (443) | 90 (302) | 1892 of 2104 | 212 unisons | 124.7 s, loop 56.3-124.7 s (2528-5599) |
| 9, 10 | - | - | - | none | - | no voice enabled |

"Unisons" are two SPC voices playing one note at one instant (song 8's
voices 2 and 6 double sample 18): one synth note, so nothing audible but
the SPC's doubled loudness is lost. Every song also loses its echo, pan,
vibrato and the rest listed above (songs 1-8 open with an echo set-up).
Song 3's tempo slide (31 to 20 over 60 steps from step 157) is in the event
times exactly. The loops of songs 3 and 5 hold no note: once the other
voices end, voice 0 loops a rest (docs/audio.md), so the port plays the
tune once and then keeps a silent 2.5 s / 2.0 s loop running, as the driver
keeps `$0E` set.

Effects (`--report`): all but 5, 8, 13, 18, 21, 25 keep every note (26
has none: it only stops the playing effect). Effect 5
keeps 4 of 8 (two voices in unison with portamento), 8 keeps 51 of 54, 13
keeps its 9 noise bursts and drops its 9 tone notes, 18 and 21 drop one
note of the other program, 25 keeps 9 of 18 (voices in unison). All lose
portamento (`$C8` in 2, 4, 5, 8, 14, 15, 17, 18, 21), pan and volume.

`--check` (lps_model.py): every song alone for 1.8 passes, then
`LPS_MusicStop`: 0 dropped note-offs, nothing left sounding, the busiest
song 107 bytes/s of the 1000 the driver sends, queue high-water 26 of 63.
Every effect alone: 0 refusals, 0 dropped offs, nothing sounding after its
end. Every song with a command 1 every 250 ms (effects 1-25 in turn): 0
dropped note-ons or offs, at most 175 bytes/s, high-water 28.

**Two bytes a tick** (tried on branch `music-experiment`, merged 2026-11-22
after the owner heard the midi2 ROM on the console and judged it good). The driver
sent one MIDI byte a 2 ms tick, 500 bytes/s on a wire that carries 3125.
Plenty on average, but notes come in bursts: where three channels end one
note and start the next together the queue holds a dozen bytes or more.
Measured on the model, a note-on reached the wire a median 10-16 ms after
its time (95th percentile 20-30, song 1 up to 64 ms), and notes due at the
same instant spread over a median 6-20 ms, up to 40; the SNES sounds them
together. `LPS_MidiTxTick` now sends a second byte in the same tick once
TDRE shows the shift register has taken the first (on the SH-1 within a bit
time, 32 us; the check gives up after `LPS_TX_POLL` reads, and the byte
waits for the next tick as before). On the model: a median 4-6 ms late
(95th 10-14, at most 24), chords spread a median 2-10 ms (at most 20).
Under LoopyMSE (its serial model sets TDRE again at once, as the chip does
when the shift register is idle) normal10 and the experiment's ROM sent the
same 1889 bytes over 1500 frames of title and demo music, the experiment
two in 869 ticks, each byte a median 4 ms and up to 20 ms sooner and none
later. Three a tick would need a wait of a byte time (320 us) inside the
interrupt; the step after this is the SH-1's DMA controller feeding SCI1
from the queue on TXI, which LoopyMSE also models.

The other lessons of loopy-shamus's console pass (2026-11-21) checked here
and not needed: a duplicate note-on stranding a voice (`LPS_NoteOn` already
releases a sounding note first), a repeat swallowed (the converter cuts a
sounding same pitch at the new note and sorts note-offs before note-ons),
ticks lost to the BIOS's vsync wait (the console logs' wall clock matches
their fields within 0.7%, normal builds included), and semitone rounding
near the boundary (every sample's notes land within 0.31 of a semitone of
their rounding, and the samples of a song round as their SNES pitches lie).

## The interface: what the glue does

The translated game calls `9D:8004` with `$1900` = command and `$1902` =
parameter (the callers are listed in docs/audio.md "Game calls"), and reads
`$2143` in three places. The glue replaces bank `$9D` (`9D:8000` and
`9D:8004`) and the four ports.

### WRAM the replaced routines write

Nothing outside bank `$9D` reads `$1840-$19FF` (a search of the listing for
every `$18xx`/`$19xx` operand finds only the callers' writes to `$1900` and
`$1902`), so none of it changes the game's behaviour. For WRAM traces to
match, the glue writes what is cheap and the trace comparison masks the
rest:

| Routine | Writes | Glue |
|---|---|---|
| `9D:8008` reset | clears `$1840-$19FF` (`9D:801A`), `$1960` = `$1860` = `$4800` (`9D:80CD`) | same |
| `9D:80DA` any | `$190A` = command when `$1900` ≠ 0 (`9D:80F5`); low bytes of `$1900` and `$1902` = 0 on exit (`9D:811B`, `811D`) | same |
| command 2 | `$1906` = parameter when it differs (`9D:8135`); context swap `$1921`, `$1840-$18FF` ↔ `$1940-$19FF`, `$1923` ↔ `$1925` (`9D:8206`); the upload's `$190A`, `$190C-$191C`, `$1940-$19FF`, `$4202/$4203` | `$1906`; mask the rest |
| command 3 | swap back (`9D:81F8`), upload, clear `$1840-$18FF`, `$1860` = end of the effect samples (`9D:81C7-81EE`) | mask |
| command 4 | `$1906` = 0 for parameters 1-3 (`9D:81B1`); `$1908` = 0 / 1 for 9 / 10 (`9D:81B5`, `81B9`) | same |

The SPC700 answers every handshake at once in the glue: the loops that wait
for an echo on `$2140` are inside the replaced routines.

### The ports the game reads

| Read | Code | Uses |
|---|---|---|
| `LDA $2143` (16-bit) | 80:892F | bit 2: loops until the fade ends (80:8935) |
| `LDA $2143` (16-bit) | 80:8984 | bit 0 (`LSR`, carry): an effect is playing, so the request priority applies |
| `LDA $2143` (16-bit) | 80:89FB | `AND #4` (no caller found) |

The reads are 16-bit (REP #$30); the high byte (`$2144`, a mirror of port 0)
is discarded by all three. The driver writes port 3 = `$14` and port 0 = the
last command byte on every main-loop pass (`$0DFD`: `$0E34-$0E3A` runs even
when port 0 is 0), so `$2143` follows the status byte within a tick: the glue
returns its model's `$14` live. Nothing outside bank `$9D` reads `$2140`,
`$2141` or `$2142`.

### The status model

The glue keeps, per group (effects `e`, music `m`): `active` (`$0D` / `$0E`),
`voices` (any voice active), the tempo in 8.8 (`$0201:$0202` + g), the
accumulator (`$0203` + g), a step counter, the tempo slide (counter `$0204`,
target `$0205`, slope `$0206`), and for music the group volume in 8.8
(`$0208:$0209`), the fade (counter `$020A`, target `$020B`, slope `$020C`),
the saved volume `$1F` and saved tempo `$20`; plus the status byte `$14`.
`um_song_spc[n]` and `um_sfx_spc[n]` (`um_spc_group_t`) give each sound's
tempo byte, tempo commands, loop steps, `busy_step` and `stop_step`.

`slope(diff, n)` is `$1798` (`um_seq.slope`): the 8-bit difference divided by
n into a signed 8.8 step.

**Every 2 ms**, effects first, then music (`$07BE-$07F6`):

    if active:
        acc += tempo >> 8
        if acc >= 256:
            acc -= 256; step += 1
            -- $0801
            if voices and step == stop_step: voices = 0     -- its last voice ended last step
            if not voices:
                active = 0                                  -- $125E (the $1585 part still runs)
            else:
                apply the sound's tempo commands at this step ($FA: tempo = a << 8,
                    slide off; $F9: slide n = a, target b, slope(b - tempo>>8, a))
                if step == busy_step: clear bit 0 (effects) / bit 1 (music)   -- $0BD4
                if step == loop_to:   step = loop_from
            -- $1585
            if slide n: tempo += slope; n -= 1; if n == 0: tempo = target << 8
            if fade n (music): gvol += slope; n -= 1
                if n == 0: $14 = 0; gvol = target << 8                        -- $15E4
            if gvol >> 8 == 0: voices = 0                                   -- $1611

(`stop_step` is the step whose `$0801` finds no active voice, one after the
last voice's end; only songs 9 and 10 (step 1) and every effect have one.
A group whose voices a fade or a command 3 turned off stops on its next
carry the same way.)

The SNES ends a fade to 0 differently from the two lines at `$15E4` and
`$1611` above (docs/audio.md "Control"): `$15F0` calls `$0BD4`, which
returns with the wrong X (`$0BF3`), so the target lands in `$0228/$0229`
instead of the group volume; only the group's voice slot 0 ends, the other
voices play on at about the starting volume / n, and `$0E` stays 1 until
the next command 2 or 3. The status bits the game reads come out the same
(`$14` is cleared at the fade's end either way). What differs is the
sound -- in play every command-4 fade is followed by a command 2 or 3, so
the only place it can be heard is the last 3.7 s of the ending, quiet
music the port silences -- and what a command 4 parameter 1-3 would do to
the group afterwards, which no game sequence sends.

**Commands**, applied synchronously in the replaced `9D:8004` (the driver has
finished a command before it echoes, so a read right after the call must see
the new status):

| Command | SPC700 (docs/audio.md) | Status model | Loopy |
|---|---|---|---|
| reset `9D:8000` | init: status 0, groups idle, T0 target `$80` until the first load (`$0784`) | all zero | `LPS_MusicStop`, `LPS_SfxSilence`; cancel the effect chain |
| 1 *n* | `$0E3D`: end the playing effect's voices (clears bit 0), `$0D` = 1, bit 0 set, group reset `$12BF`, header | e: active, voices, step 0, tempo = `um_sfx_spc[n].tempo` << 8, slide off; bit 0 = 1 | `LPS_SfxSilence()`; then start part `um_sfx[n].first_part` and each next part at `um_sfx_part_ms[]` ms after the command (2 ms clock); `n_parts` 0 (effect 26): nothing more |
| 2 *n*, *n* = `$1906` | nothing reaches the driver (`9D:8133`) | none | none |
| 2 *n*, *n* ≠ `$1906` | `$0F74`: every voice of both groups off, `$14` = 0; `$0EC1`: `$0E` = 1, bit 2 cleared, bit 1 set, `$12BF` (fade and slide counters 0, group volume `$FF`), header | $14 = 2; m: active, voices, step 0, tempo from `um_song_spc[n]`, gvol `$FF00`, fade and slide off; e: voices 0 | `LPS_SfxSilence()`, cancel the chain; `LPS_MusicPlay(&um_song[n])` for 1..10; *n* = 0 or above 10: `&um_song[0]` (stop) |
| 3 | `$0F74` (all voices off, `$14` = 0), `$1281` (effect group reset), receive | $14 = 0; m.voices = e.voices = 0; `active` flags and the music fade counter stay (the next carry stops each group) | `LPS_MusicStop()`, `LPS_SfxSilence()`, cancel the chain |
| 4, 1/2/3 | `$0F00`/`$0EFC`/`$0EF8`: fade to 0 over 16/64/127 steps, bit 2 set | fade n = 16/64/127, target 0, slope(0 - gvol>>8, n); bit 2 = 1 | `LPS_MusicFadeOut(n × 512 / (tempo>>8))` ms when music plays |
| 4, 4 | `$0F1D`: `$1F` = volume, fade to half over 5 steps, bit 2 | `$1F` = gvol>>8; fade 5 to `$1F` >> 1; bit 2 = 1 | `LPS_MusicThin(1)` (decision 4 below) |
| 4, 5 | `$0F2B`: fade back to `$1F` over 5 steps, bit 2 | fade 5 to `$1F`; bit 2 = 1 | `LPS_MusicThin(0)` |
| 4, 6/7 | `$0F35`/`$0F54`: `$20` = tempo, slide over 16 steps to tempo × 2 (8-bit `ASL`) / ÷ 2 | slide 16 to `(t << 1) & $FF` / `t >> 1` | none (no caller) |
| 4, 8 | `$0F62`: slide back to `$20` over 16 steps | slide 16 to `$20` | none (no caller) |
| 4, 9/10 | `$29` = 0 / 1 (stereo / mono pan, `$16DF`) | none | none |

Consequences the model reproduces on purpose:

- **A command 4 in the same frame as a command 4 before it is lost**
  (decision A8, 2026-11-22; docs/audio.md "Open questions"): the 65816
  side runs (`$1906` cleared by 9D:81B1, `$1908` by 9D:81B5/81B9), the
  driver part does not, as Mesen showed twice. In the game this is only
  the title set-up's fade after its stereo command, so back at the title
  after a song the title song starts at once, with no fade and no wait at
  80:892F.

- **A fade on a stopped group never ends.** Music steps run only while `$0E`
  ≠ 0 (`$07DA`). After songs 9/10, a finished fade to 0 in the model (on
  the SNES the group plays on, above) or a command 3 with no song after it,
  a command 4
  parameter 1 leaves bit 2 set, and 80:892F waits forever, as it would on
  the SNES. Whether play can reach that is for the trace comparison; the
  glue must not "fix" it.
- **A finished fade clears every status bit** (`$15E4`), bit 0 included,
  so an effect still sounding stops blocking lower-priority requests. The
  half-volume fades on pause and resume (80:EAE1, 80:EB2D) do it too.
- Bit 0 clears at the step the effect's first voice ends, not when it is
  silent (effect 26 at its first step, ~18 ms).
- `$1A04` is never lowered (80:899D is its only writer after reset,
  80:80BF): with bit 0 clear any request is taken, while it is set only a
  priority at least the last one's.

**Timing.** The busy loop at 80:892F runs while the tick advances the
model: on the cartridge the 500 Hz interrupt that calls `LPS_Tick(2)` also
steps the model (before `LPS_Tick`), so the loop exits after the 16 steps
(about 300 ms at tempo 27), with the frame interrupt running as on the SNES.
A build with no timer (the host replay) advances the model by one tick per
`$2143` read while bit 2 is set, or by the frame's 16.7 ms per frame
boundary; either keeps WRAM exact, since the loop's iteration count is not
stored. Commands come from the main line and the model ticks in the
interrupt: apply commands with the tick masked.

### Effect glue, concretely

    on command 1 n:
        LPS_SfxSilence();                       /* $0E3D ends the last effect */
        chain = { um_sfx[n], t = 0, next = first_part } if n_parts else none
    every 2 ms, before LPS_Tick(2):
        while next < first_part + n_parts and t >= um_sfx_part_ms[next]:
            LPS_SfxPlay(next++)
        t += 2
        if loop_part != 0xFF and t >= end_ms: t -= end_ms - loop_ms; next = first_part + loop_part
        else if next == first_part + n_parts: chain = none

Continuation parts are started with plain `LPS_SfxPlay` (no silence): a
part's notes are all released before the next part starts. `--check` runs
exactly this. Bank: `LPS_SfxSetBank(&um_sfx_bank)` once at start-up.

## Decisions for the owner

These need ears on real hardware; the tool changes them from
`instruments.toml` alone.

1. **The role map.** Bass and accompaniment share program 1, melody and
   counter-melodies share program 90, so every part of every song is kept
   but eleven timbres become two. The alternative is one preset per sample
   (the top three programs per song win and the bass, then a melody line,
   drops out), or per-song `channels` overrides.
2. **The presets.** 1 (piano/harpsichord) for the reduction, 90 (bowed pad,
   a soft lead) for the melodies, 96 (kalimba) and 108 (synth) for the tonal
   effects, the kit slots for the drums and noises: all chosen from
   descriptions, none heard. Candidates: 100 (strings) for sample 9's pads,
   87 (bass) if the bass gets its own channel, 16 (organ) for the leads.
3. **The bass octave.** Sample 8 sounds at MIDI 24-49; `transpose = 12`
   lifts the line whole. Without it the lowest notes fold alone.
4. **Pause half volume** (command 4 parameters 4/5, 80:EAE1/80:EB2D). The
   synth has no volume; the port leaves the music at full level. Options:
   thin the arrangement while paused (a thinning like `LPS_MusicFadeOut`
   that does not end, which the library does not offer), or silence.
   **DECIDED 2026-11-22: thin.** `LPS_MusicThin` (added to the library's
   sequencer) holds the fade's first stage: a note-on is dropped on a
   channel already sounding a note, so chords and the second melody line
   drop and the melody and drums go on. Over each song once through: 27-55%
   of the note-ons dropped (72% in song 3), nearly all on the reduction
   (program 1) and the melody channel's second line; `--check` plays every
   song thinned and finds nothing left sounding. A new song clears it.

Decided 2026-11-22 as well (the owner, after the console pass): the role
map (1), the presets (2) and the bass octave (3) stay as they are, every
instrument having sounded fine on the console; the stereo / mono option
stays without effect (A7). Still open: 5 and 6.
5. **Effects over music.** On the SNES an effect takes its DSP voices (6
   and 7 for most) from the music, which falls silent there until the effect
   ends (`$1123-$112B`, resumed by `$0BD4`). The port leaves the music
   whole.
6. **Kit keys for the noises** (samples 20-24, 28) and **the drum map**
   (snare 39, hat 71, cymbal 49, kick 36, toms 45-48, accent 81).

## Candidate DIFFERENCES.md entries

Since 2026-11-22 `DIFFERENCES.md` rows 7-9 carry the timbre, arrangement,
dynamics, space and pitch-motion entries below and the pause; the effects
over music (decision 5) and the tempo commands are still only candidates.

- **Timbre**: 28 BRR samples played by five uPD937 presets and six kit
  slots (instruments.toml); ADSR, fine tune (rounded to the semitone), noise
  and sample-specific envelopes are not reproduced.
- **Arrangement**: three music channels for eight voices; doubled unisons
  sound once; over six/four notes the oldest note is released early
  (songs 3, 4: 10 notes).
- **Dynamics**: velocity, voice and group volume, the fades (`$F7`,
  command 4 parameters 1-3 become a note thinning), pause half volume
  (parameters 4/5) have no effect.
- **Space**: pan, echo, and the stereo / mono option (`$29`, 80:EDBA) have
  no effect.
- **Pitch motion**: vibrato, tremolo and portamento (effects 2, 4, 5, 8, 14,
  15, 17, 18, 21 glide on the SNES) are not reproduced.
- **Effects**: one note at a time on one program; effects 5, 8, 13, 18, 21,
  25 lose notes (above); an effect no longer silences the music voices it
  shares on the SNES.
- **Tempo commands** 4 parameters 6-8 (double, half, restore) do not
  change the Loopy's playback (no caller in the game).
- **The ending's last 3.7 s**: the SNES keeps quiet music playing after
  the ending's fade to 0 (the driver bug above, docs/audio.md "Control");
  the port is silent there.

(Command 2 parameter 0, once listed here, is no difference: both callers
of `80:88E5` find `$1906` = 0, so the SNES receives nothing, as the port;
docs/audio.md "Command 2 parameter 0".)
