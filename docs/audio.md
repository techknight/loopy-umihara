# Sound driver and music data

Everything below is read off the 65816 code in bank `$9D` (and the game's
calls into it) and the SPC700 driver it uploads. SPC700 addresses are
written `$XXXX (SPC)` or just `$XXXX` inside the SPC sections; 65816
addresses are `BB:AAAA`. Emulator runs only **verify** (last section).

Tools:

- `tools/um_spc.py` rebuilds the SPC700 RAM image (IPL upload, effect set,
  song n): `python tools/um_spc.py --song 5 --image ../ref/audio/spc_ram.bin
  --map --list`.
- `tools/dis_spc700.py` disassembles the driver from that image:
  `python tools/dis_spc700.py <rom> --table 18C0:176 --table 1A20:176
  --table 1B80:176 --out build/spc.lst --io-xref`.
- `tools/um_seq.py` decodes every song and effect into note events:
  `--dump 5`, `--dump sfx8`, `--selftest` (SHA-1 per sequence,
  `test/golden/audio_seq_sha1.txt`), `--check-log` (against Mesen).
- 65816 listing with the audio entry points:
  `python tools/dis65816.py <rom> --entries tools/um_entries.txt --entries
  tools/um_entries_audio.txt --out build/audio.lst --report
  build/audio_routines.txt`.

## 65816 side

### Entry points

| Entry | Code | What |
|-------|------|------|
| `9D:8000` | `JSR 9D:8008; RTL` | reset upload (from `80:80B6`) |
| `9D:8004` | `JSR 9D:80DA; RTL` | command: `$1900` = command, `$1902` = parameter |

Both run with DB=`$1D` (`LDA #$1D; PHA; PLB`) and D=`$1900`
(`9D:800F-8017`, `9D:80E6-80EE`), so direct-page `$00` is `$1900` and
`STA $2140` writes `$1D:2140`. Every call site uses the `$1D` mirror:
`JSL $1D:8000` at `80:80B6`, `JSL $1D:8004` at `80:8161`, `80:88F6`,
`80:892B`, `80:8951`, `80:EAED`, `80:EB39`, `80:EDD6`, `JML $1D:8004` at
`80:8903`, `80:8962`, `80:89F7`; the whole ROM holds no `$9D` form of these.
So the code runs in bank `$1D` (this document keeps the `9D:` names), and an
emulator callback must name `$1D:xxxx` addresses (Verification).

### Reset upload (9D:8008)

1. `9D:801A-8021`: clears `$1840-$19FF`.
2. `9D:8025-802B`: waits for `$2140/1 = $BBAA`.
3. `9D:802F-80C3`: the IPL protocol over the list at `9D:8808`
   (`[u16 size][u16 dest]` + data; counter in `$190A`; the kick byte `$CC`
   at `9D:8053`; the next block's counter is the old one + 3,
   `9D:8075-8079`). A zero size ends the list; its dest is the jump.
   The list holds two chunks: **`$0700-$1CDF`** (5600 bytes, the driver
   and its tables) and **`$1D20-$1D4B`** (44 bytes, the drum kit); jump
   **`$0700`**.
4. `9D:80C5-80D5`: `$2140 = 0`; `$1960 = $1860 = $4800` (the sample area
   start for both contexts); a `$0800`-iteration delay loop.

### Command dispatcher (9D:80DA)

`$1900` = 0 does nothing. Otherwise `$190A` = command (`9D:80F5`), then:

| Cmd | Handler | Ports | Meaning |
|-----|---------|-------|---------|
| 1 | `9D:814E` | `$2141` = param, `$2140` = 1, wait for echo on `$2140`, all four zeroed | play effect *param* (SPC `$0E3D`) |
| 2 | `9D:812A` | if param = `$1906`: ports zeroed only. Else `$1906` = param, swap to the song context (`9D:8206`), upload (`9D:8236`) | load and start song *param* (SPC `$0F74`, `$0EC1`) |
| 3 | `9D:81BF` | swap to the effect context (`9D:81F8`), upload (`9D:8236`), then clear `$1840-$18FF` (the song context) and set `$1860` = end of the effect samples (`9D:81D5-81EE`) | load effect set *param* (SPC `$0F74`, `$1281`, `$0FD3`) |
| ≥4 | `9D:8170` | `$2141` = param, `$2140` = cmd, wait for echo; `JSR ($819D + 2(param-1))`; ports zeroed | driver control (SPC `$0EDC`, below) |

`9D:819D` table (command 4's 65816-side bookkeeping): parameters 1-3 →
`9D:81B1` (`STZ $1906`, so the next command 2 always reloads), 4-8 →
`9D:81B4` (`RTS`), 9 → `9D:81B5` (`STZ $1908`), 10 → `9D:81B9`
(`$1908 = 1`).

**Contexts.** `9D:8217` swaps `$1940-$19FF` with `$1840-$18FF` and `$1923`
with `$1925`; `$1921` records which is in `$19xx` (`9D:8206` sets it for
songs, `9D:81F8` clears it). Each context is a sample list `$1940`
(16 words, ids), load addresses `$1960`, sizes `$1980`.

**Upload (9D:8236).** Parameter n, index `n-1` (`9D:8239-823B`). The
counter `$190A` (starting at the command number) goes on `$2140` for every
byte group; it skips 0 (`9D:8314-8318`) except in the directory and
instrument phases, which restart it at 0 (`9D:85E7`, `9D:86E7`). Phases:

1. **Sequence** (`9D:824A-8321`): sound-bank pointer = list[(n-1)×3]
   (list = header 0 for command 3, header 1 for command 2); `[u16 size]
   [u16 unused]` then size bytes, one per handshake on `$2142`. The SPC
   stores the first two bytes as the pattern-table pointer (`$0222+group`)
   and the rest from `$3100` (effects) or `$2000` (songs) (`$0FD3-$1012`).
2. **Sample list** (`9D:8322-8391`): 16 ids at list[(n-1)×16] (header 2 or
   3) into `$19C0`/`$19E0`. Ids already in `$1940` are marked kept in
   `$19A0` and dropped from `$19E0` (`9D:8395-83BA`).
3. Choice (`9D:83BC-8498`), sent with `$2140` = 0:
   - context empty: `$2142/3` = `$1960` (load address), `$2141 = $11`
     (`9D:83EF`) → the SPC receives BRR data at that address (`$105C`);
   - nothing new: `$2141 = $FF` (`9D:83D8`) → the SPC skips to the
     directory (`$101A`);
   - otherwise each kept sample above a gap is moved down (`$2141 = 0`,
     then source, destination and size words, `9D:843B-8479`, SPC
     `$1024-$105A`), and `$2141 = $22` with the new free address.
4. **BRR data** (`9D:849A-85D1`): for each new id, bank pointer =
   header 4[id×3]: `[u16 size][u16 base]` then the BRR bytes, sent three
   per handshake on `$2141-$2143`. Load address `$1960[k]`, size to
   `$1980[k]`, next address `$1962[k]` (`9D:8569-857A`).
5. **Directory** (`9D:85E9-86E4`): for every id in `$1940`, header
   5[id×3] = `[u16 start][u16 loop]`; each is sent as `value - base +
   load address` (`9D:869A-86A1`, `86C6-86CD`; `base` is `$191C`, the last
   uploaded sample's word, `$0010` for every sample). The SPC writes them
   as DIR entries from `$1E00` (effects) or `$1E40` (songs) (`$1086`).
6. **Instruments** (`9D:86E7-87AB`): for every id, header 6[id×6] bytes
   1-5 with the id: `$2141` = id, `$2142/3` = bytes 1-2; then bytes 3-5 on
   `$2141-$2143`. The SPC clears 96 bytes and stores 6-byte records from
   `$1E80` (effects) or `$1EE0` (songs) (`$10AC-$10EF`).
7. `9D:87AE-87C7`: `$2140` = the command number, wait for echo, all ports 0.

In play every command 3 clears the song context (step 3 above), so the
following command 2 always takes the "context empty" path: effect samples
from `$4800`, the song's samples straight after them.

**Sound bank addresses (9D:87C9).** Pointers in the bank are 24-bit
offsets. The middle and high bytes as a word get `$1DA0` (< `$60`),
`$1E20` (< `$E0`), `$1EA0` (< `$160`), `$1F20` (< `$1E0`), `$1FA0`
(< `$260`) or `$2020` added: offset 0 is `9D:A000` and the space runs on
through the upper halves of banks `$9E`, `$9F`. In this 1 MB image, file
offset = `$EA000` + offset.

Header at offset 0 (seven 3-byte pointers; `9D:824A`, `825B`, `8328`,
`8339`, `849E`, `85EB`, `86EB`):

| # | Offset | Holds |
|---|--------|-------|
| 0 | `$000015` | effect-set sequence pointers (one set) |
| 1 | `$0006B6` | song sequence pointers (10 songs) |
| 2 | `$0006A6` | effect-set sample lists (16 bytes per set) |
| 3 | `$005F03` | song sample lists (16 bytes per song) |
| 4 | `$005FA3` | sample data pointers, by id |
| 5 | `$005FFA` | sample start/loop pointers, by id |
| 6 | `$00F03D` | instrument records, 6 bytes by id |

### Game calls

| Routine | What |
|---------|------|
| `80:8907` | **music**: A = song (6 bits). `$1A00` bit 15 clear (after reset or `80:88E5`) → straight to the commands below (`80:8910-8913` → `80:8937`). Else the same song as `$1A00` → nothing (`80:891B`), a different one → command 4 param 1 (fade) and a wait, with no yield, until `$2143` bit 2 clears (`80:892F-8935`). Then `$1A00` = song \| `$8000`, command 3 param 1, command 2 param song. |
| `80:88E5` | `$1A00` = 0, command 3 param 1, command 2 param 0. From reset (`80:80C5`) and the end of the ending (`80:86F5`); both times `$1906` = 0, so the command 2 sends nothing (below). |
| `80:EDBA` | command 4 param 9, or 10 when `$1A00` bit 14 is set (stereo / mono). From the title setup `80:EC10` and `80:EFC4`, which toggles `$1A00` bit 14. |
| `80:89E9` | command 4 param 3 (slowest fade). From `82:D061` when `$0270` reaches `$0D00`. |
| `80:EAE1` / `80:EB2D` | command 4 param 4 / 5 (music to half volume / back), with effect request `$18`, on pause and resume. |
| `80:89FB` | returns `$2143 AND 4` (the fade-busy bit). No caller found by byte search. |
| `80:8968` | **effect request**, A = request 0..`$1F` (below). |
| `80:8140-8161` | kernel, every frame: if `$1A06` bit 15, clear it and send command 1 with param `80:89C9[$1A06 & $FF]`. |

**Effect request (80:8968).** Priority = `80:89A9[r]`. Request `$1B` is
only taken when the pending request is 8 (`80:896F-897D`). If a request is
pending (`$1A06` bit 15) or an effect is playing (`$2143` bit 0), the new
one is taken only if its priority ≥ `$1A04` (`80:898A-8994`). Taken:
`$1A04` = priority, `$1A06` = r \| `$8000`. The kernel sends it at most
once per frame, so one effect per frame reaches the driver.

`$1A04` has no other writer than `80:899D` and the reset (`80:80BF`): it is
the priority of the last request taken, and nothing lowers it when the
effect ends. The end shows instead as `$2143` bit 0, which the driver clears
as soon as any effect voice ends (`$0BDE`, in `$0BD4` while `$0F` = 0, the
effect group, `$1394`), and also on commands 2 and 3 (`$0F84`) and at the end
of any music fade (`$15E4`). With the bit clear and nothing pending the
priority test is skipped (`80:8982-8988` → `80:8996`), so the next request is
taken whatever its priority and `$1A04` drops to it. **Verified** (command
stream, Verification): effect 26 (request `$1A`, priority `$FF`) clears bit 0
at its first step (two `$0BDE` in the same frame), and the next request, 4
(priority `$10`), finds `$1A04` = `$FF` and `$2143` = `$02`, is taken, and
sets `$1A04` = `$10`.

**Command 2 parameter 0.** It reaches the driver only when `$1906` ≠ 0
(`9D:8131-8133`), and both senders find `$1906` = 0, so it sends nothing:
`9D:813D-814B` zero the four ports and the driver, reading port 0 = 0 at
`$0DFD`, does nothing.

- At reset `9D:801A` has just cleared `$1840-$19FF`.
- `80:86F5` closes the ending, taken when the next-field byte is `$FF`
  (`80:85DC-85DF` → `80:8618`; fields `$26`, `$2F`, `$30`, `$34`). Its loop
  (`80:8635-86D2`) leaves only on `$0202` bit 15 (`80:86CD-86D0`), and the
  only setter of that bit it reaches is `82:D073`, at `$0270` ≥ `$0D78`. The
  other setters (`80:8B2B`, `80:A903`, `80:AA2E`, `80:EAAC`, `80:EBA5`,
  `80:EFB6`) lie under `80:8B34`, `80:972F`, `80:EA95` and the title, which
  the loop never calls (calls and `80:8A04` trampolines followed through the
  listing). `$0270` is 0 when the 240-frame count `$0272` runs out
  (`80:868F` → `82:CFE2`) and rises by one every second frame (`$0274` +=
  `$80`, a carry into its high byte steps `$0270`, `82:D040-D053`), so it
  passes `$0D00`, where `82:D061` calls `80:89E9`: command 4 parameter 3, a
  fade over 127 steps, whose 65816 side clears `$1906` (table `9D:819D` →
  `9D:81B1`) whether or not the driver sees the command. No command 2 can
  come in between: `80:8907` and `80:88E5` have no other call sites in the
  ROM (byte search) and none of them is reachable from the loop, and
  `80:86E7-86F3` only yields for 120 frames (tasks 1-3 run the idle loop,
  `80:808D-80B3`).

So the "song 0" upload never runs. (Had it run, index `$FF` takes the
sequence pointer at `9D:A9B3`, `$CAE918`, which `9D:87C9` turns into
`$EB:0918`: word `$CAE9` + `$2020`, a lower-half address whose contents
depend on the cartridge's decoding, not on the ROM image.) After the
ending `80:86F9` → `80:85B8` → `82:DC3A` plays song 3 (`82:DC94-DC97`)
without a fade, since `80:88E5` left `$1A00` = 0. **Verified** (command
stream): at reset command 2 parameter 0 writes the ports four times (the
zeroing) and the SPC dispatches nothing; in a run forced into the ending,
the same at `80:86F5` with `$1906` = 0 after `82:D061`'s command 4
parameter 3.

## SPC700 memory map

| Range | Contents |
|-------|----------|
| `$0000-$00DF` | driver zero page (cleared `$0700-$070A`) |
| `$00F0-$00FF` | I/O |
| `$0100-$01DF` | stack (SP = `$01DF`, `$0701-$0703`) |
| `$0200-$06FF` | group and voice work arrays (below); `$0100-$0712` cleared at init |
| `$0700-$0712` | init code, overwritten by its own clear (see Init) |
| `$0713-$183F` | driver code |
| `$1841-$185A` | pitch table, 13 words C..C (`$0CC5`) |
| `$185B-$187A` | echo FIR sets, 8 bytes each (`$099B`) |
| `$187B-$188A` | gate table, 16 (`$0D5B`) |
| `$188B-$189F` | pan curve, 21 (`$16F9`) |
| `$18A0-$18AF` | velocity table (`$0D6F`): `$07,$0F..$7F` |
| `$18B0-$18BF` | volume steps for `$90-$9F` (`$08C4`): `$0F,$1F..$FF` |
| `$18C0-$1A1F` | command table, normal mode (`$0868`) |
| `$1A20-$1B7F` | command table, pattern mode (`$0892`) |
| `$1B80-$1CDF` | command table, inside a pattern (`$08AE`) |
| `$1D20-$1D4B` | drum kit, 11 × 4 bytes (`$0BFB`) |
| `$1E00-$1E3F` | DIR entries 0-15: effect-set samples (DSP `DIR = $1E`, `$0758`) |
| `$1E40-$1E7F` | DIR entries 16-31: song samples |
| `$1E80-$1EDF` | effect-set instrument records |
| `$1EE0-$1F3F` | song instrument records |
| `$2000-$30FF` | song sequence (song 1 is the longest: `$2000-$3013`) |
| `$3100-$3783` | effect sequences: 26 pointers, then data |
| `$4800-$722F` | effect-set BRR samples (11) |
| `$7230-…` | song BRR samples (end `$94B6` song 3 … `$CCD2` song 1) |
| ESA page `-$FEFF` | echo buffer: ESA = `256 - 8×EDL` (`$1410`), cleared by `$13E9-$13FA`; `$F700` at init, `$BF00` for EDL 8, `$CF00` song 1 (EDL 6), `$9F00` song 3 (EDL 12) |

Work arrays are indexed by X = 2 × voice, plus `$10` for the music
group (`$1324`, `$1336`): e.g. `$0240+X` duration, `$0241+X` gate,
`$05A1+X` track pointer, `$4F+X`/`$50+X` flags. Group arrays `$0200+g`
(g = `$28` = 0 effects, `$10` music): `$0202` tempo, `$0203` tick
accumulator, `$0209` group volume, `$0222` pattern table, `$0224` DIR
address, `$0226` instrument table address.

## SPC700 driver

### Init ($0700)

1. Clears `$00-$DE`; then `$0100` upward. The loop at `$0712` clears its
   own first byte; on the next pass `$0712` is a `NOP` and `$0713` reads
   as `EOR A,#$FC`, which flips A to `$FC` and back to 0; when A is 0 again
   the `BNE` at `$0715` falls through to `INC $49`, `$49` becomes 8 and the
   loop ends. Net effect: `$0100-$0712` cleared, then `$8000-$FEFF`
   (`$071E-$072C`). **Verified** (the Mesen dump has `$0700-$0712` zero and
   `$0713` onward intact).
2. `$0730-$0782`: ports 1-3 = 0; DSP ESA = `$F7`, EDL = 1 (`$13B0`), EVOL
   = 0 (`$141D`), MVOL L/R = `$50`, DIR = `$1E`, PMON = NON = 0, voice
   registers 0-7 of every voice = 0.
3. `$0784-$0792`: T0 and T1 targets `$80`, timers on.
4. Every voice of both groups inactive (`$0794-$07A8`).

### Main loop ($07AA)

1. `$0DFD`: command poll (below).
2. Y = T0OUT; zero → back to 1. T1OUT nonzero steps the echo delay
   `$2E` toward `$2D` (`$07B3-$07BC`).
3. Effects (`$0D` ≠ 0): `$0203 += $0202 × Y` (low byte); carry → one
   effect step (`$1394`, `$0801`, `$1585`).
4. Music (`$0E` ≠ 0): the same with `$0212/$0213` (`$13A2`, `$0801`,
   `$1585`).
5. `$1555` (noise clock and echo volume slides), `$10F2` (DSP output).

### Commands ($0DFD)

Port 0 ≠ 0: `$1D` = port 0, `$1E` = port 1. 1 → `$0E3D`, 2 → `$0F74` +
`$0EC1`, 3 → `$0F74` + `$1281` + `$0FD3`, 4 → `$0EDC`. Always then port 3
= `$14` (status) and port 0 = `$1D` (the echo the 65816 waits for).

- **Effect** (`$0E3D`): active effect voices stop (`$0BD4`); `$0D = 1`,
  status bit 0 set; group reset (`$1281`: DIR `$1E00`, instruments
  `$1E80`, voices reset by `$12BF`); header = word `$3100[2(param-1)]`.
- **Header** (`$0E6A`): tempo byte → `$0202+g`; 8 enable bytes (nonzero =
  voice active); 8 track pointers → `$05A1+X`; every duration counter = 1.
- **Song** (`$0F74`, `$0EC1`): both groups' voices stopped; KOFF all,
  PMON = NON = 0, EDL 1, EVOL 0; **T0 target `$10`** (500 Hz), T1 `$80`;
  `$0E = 1`, status bit 1 set, bit 2 cleared; `$12A0` (DIR `$1E40`,
  instruments `$1EE0`); receive (`$0FD3`); header at `$2000`.
- **Effect set** (`$0F74`, `$1281`, `$0FD3`): the same stop and timer
  setup; receive with header data at `$3100`.
- **Control** (`$0EDC`, table `$0EE4`, index param-1):

| Param | Handler | Effect |
|-------|---------|--------|
| 1 | `$0F00` | music volume fade to 0 over 16 steps, status bit 2 |
| 2 | `$0EFC` | fade to 0 over 64 steps |
| 3 | `$0EF8` | fade to 0 over 127 steps |
| 4 | `$0F1D` | save volume in `$1F`; fade to half over 5 steps |
| 5 | `$0F2B` | fade back to `$1F` over 5 steps |
| 6 | `$0F35` | save tempo in `$20`; slide to double over 16 steps |
| 7 | `$0F54` | slide to half tempo over 16 steps |
| 8 | `$0F62` | slide back to `$20` |
| 9 | `$0F6C` | `$29 = 0`: stereo |
| 10 | `$0F70` | `$29 = 1`: mono (pan forced to centre, `$16DF-$16F1`) |

When a fade ends (`$15E2-$15F0`) `$14` (all status bits) is cleared. A
target of 0 does **not** stop the group. `$15F0` calls `$0BD4` with X =
`$28`, which ends the group's voice slot 0 only, and returns with X = `$26`
(`$0BF3`), the slot after the last once `$0801` has run (`$28` + 16,
`$1324`, `$1336`). So `$15F3-$15FF` store the target into
`$0208/$0209+$26` and `$020E+$26` (`$0228/$0229`, `$022E` for music), and
the group volume keeps its last-but-one value, about start/n (`$0FF0` after
a 16-step fade from `$FF`). `$1611`, which ends every voice while
`$0209+g` is 0, does not fire: the other voices play on at that volume and
`$0E` stays 1 until the next command 2 or 3 (`$0F74`). No sequence uses
`$F6` or `$F7`, so only command 4 parameters 1-3 come here. **Verified**
(command stream, ending run): at the end of the field-start fade
(parameter 1) and of the ending's (parameter 3) SPC X = `$20`, `$0228/9` =
0, `$0218/9` = `$0FF0` and `$02F4`, music voice 0 off and 1-6 active; after
the ending's, `$0E` stays 1 through the 3.7 s before `80:88E5`'s command 3.

**Status (port 3 = `$14`)**: bit 0 effect playing (`$0E56`; cleared when
any effect voice ends, `$0BDE`), bit 1 music playing (`$0EC7`, `$0BEE`),
bit 2 fade in progress (`$0F1A`).

### Timing

Timer 0 counts at 8 kHz; after the first load its target is `$10`
(`$0FC6`): a tick every **2 ms** (500 Hz). The init target `$80` (62.5 Hz)
only applies before any load. Per tick a group adds its tempo byte T to an
8-bit accumulator; each carry is one **step**, so a step lasts `256/T`
ticks = `512/T` ms. Songs use T = 23-31; the title (song 5) T = 25: a step
every 20.48 ms. Durations in this data are multiples of 12 and 96 is the
common long value, so 24 steps reads as a quarter note: at T = 25 that is
122 beats a minute (`60000 × T / 12288`) — a reading of the data, not a
driver constant.

The accumulator is not reset when a song starts, and the multiply at
`$07C5` keeps only the low byte of T × ticks (one step at most per loop
pass).

### Voices and groups

Eight DSP voices, two sequencer groups (effects g = 0, music g = `$10`),
each with eight voice slots mapped to DSP voices 0-7. `$10F2` serves the
effect group first; a music voice whose DSP voice is held by an active
effect voice is not written (`$1123-$112B`). When an effect voice ends
(`$0BD4`) the music voice on that DSP voice gets flags `$B8` (instrument,
volume, pitch, key on) and resumes.

Per-voice flags `$50+X`, turned into DSP writes by `$10F2`:

| Bit | Set by | Output |
|-----|--------|--------|
| 7 | a note read with gate counter 0 (`$0D46`) | pitch, **KON** |
| 6 | gate expiry (`$0844`), rest (`$0D3C`) | **KOFF** (unless bit 7) |
| 5 | instrument `$E4`, drum note, `$B0` (`$0A48`, `$183A`) | SRCN, ADSR1, ADSR2, GAIN and **KON** |
| 4 | pan/volume change (`$173B`) | VOL L/R |
| 3 | pitch computed (`$0D24`) | pitch |
| 2 | echo on (`$09B2`) | EON |

`$4F+X`: bit 7 active, bit 6 pattern mode, bit 5 inside a pattern, bit 4
noise (NON). Global DSP writes `$121F-$123D` from table `$124A`/`$1254`:
KOFF ← `$4D`, PMON ← `$2C`, NON ← `$43`, KOFF ← `$31`, KON ← `$4C`, FLG
← `$2A` (noise clock in the low 5 bits), EON ← `$2B`, EFB ← `$2F`,
EVOL R/L ← `$35`/`$33` (the last four only while the echo delay is
settled).

### Step ($0801)

For each active voice slot:

1. `$0240` (duration) − 1. At 0 the track is read (`$084C`) until a note,
   rest, repeat-note, noise note or end; then `$1443` (modulation start).
2. Otherwise, if `$0241` (gate) ≠ 0, it counts down; at 0 → key off
   (bit 6) and portamento off; else `$14B0` (vibrato, tremolo,
   portamento, slides).

No active voice left → the group stops (`$125E`). Then `$1585`: tempo
slide and group volume fade, and `$1611` for every slot (volume, pan and
tremolo slides; group volume 0 deactivates).

**Key-on rule.** A note (or `$FB`, or a noise note) sets key-on only if
the gate counter is 0 when it is read (`$0D41`). Gate = `((gate_table[hi]
+ 1) × duration) / 128` (`$0D4C-$0D67`). With the top gate entry (`$7F`:
gate = duration) the counter is 1 when the next note is read, so that
note **slurs** (pitch change only). A gate of 0 (short notes with a small
gate entry) never keys off; the next note keys on.

**The gate counter at a start.** Nothing that starts a sequence clears
`$0241`: `$12BF` resets `$0321 $0682 $0280 $02A0 $02A1 $0480 $0400 $0461
$0380 $04C1 $0561 $0301 $4F $50` and the pan (`$12C5-$12FB`), of the two
counters the header sets only `$0240` = 1 (`$0EB3-$0EB5`), and `$0F74`
clears only `$4F`/`$50`. Its only writers are the step (`$0835`), a note
(`$0D67`) and a rest (`$0D31`, 0). So a slot cut off mid-note (`$0F74` on
commands 2 and 3, `$0BD4` from `$0E3D` ending the last effect or from a
fade's end) or ended right after a full-gate note keeps its count, and the
next sequence's first note there gets no bit 7 (`$0D41`) and skips the
reset of the vibrato and tremolo counters `$04A1 $04A2 $0501 $0541 $0542`
(`$0C40-$0C5A`). It still keys on, and no note slurs: in its first step
every enabled voice of every song and effect reads either a rest, which
zeroes the count, or an instrument `$E4`, `$B0` or a drum before its first
note (effect 26's voices just end), and bit 5 keys on whatever the gate
(`$1131-$115A`) while bit 3 writes the pitch (`$1195`). The note's own gate then replaces the count
(`$0D67`). Decoding all 36 sequences with a count of 1, 2, `$7F` or `$FF`
preset on every voice gives the same events as from 0. What a stale count
can change is when the vibrato of a first note starts (`$E8` sets delay,
rate and depth, `$0D7F-$0D9A`, not those counters); three such notes are
audible with vibrato on: song 3 voices 0 and 1, effect 3 voice 7. The
other songs' first notes are the silent note 0 set-up, and no first note
has tremolo.

### Track format ($084C)

A track byte `< $50` is a note, a pattern number or a drum, by mode; `≥
$50` indexes the mode's command table (`byte − $50`).

| Mode (`$4F` bits 6,5) | Table | Byte `< $50` |
|---|---|---|
| 0,x normal | `$18C0` | **note** n (`$0C26`) |
| 1,0 pattern mode (`$FE`) | `$1A20` | **call pattern** n: return address → `$0641`, pointer = word `[$0222+g] + 2n` (`$0DCB`) |
| 1,1 inside a pattern | `$1B80` | **drum** n (`$0BF6`): kit entry `$1D20 + 4n` = sample, pan, echo flag, note |

The three tables are the same except `$FF`: in a pattern it returns
(`$0DB6`, pointer = `$0641`, bit 5 cleared).

**Note** (`$0C26-$0D75`): pitch note = n + group transpose (`$020F`,
never set by a command) + voice transpose `$02A1`, fine = `$02A0`; then
two bytes: **duration** (steps) and **gate:velocity** (high nibble → gate
table `$187B`, low → velocity `$18A0`).

**Pitch** (`$0CA6`): with word = note:fine, first +(n−40) in the fine byte
for n ≥ 40, −2(7−n) for n < 7 (`$0CA8-$0CBA`). Octave = n div 12, entry =
n mod 12 of the table `$1841` (`$085F $08DE $0965 $09F4 $0A8C $0B2C $0BD6
$0C8B $0D4A $0E14 $0EEA $0FCD $10BE`), linearly interpolated by fine; × 2
>> (7 − octave); × the instrument's 8.8 multiplier (`$0CF6-$0D1F`). E.g.
drum note `$30`, multiplier `$03D0`: `$07FB`.

Commands (argument counts from the handlers):

| Byte | Args | Handler | Meaning |
|------|------|---------|---------|
| `$50` | 2 | `$0AA7` | jump to address |
| `$51` | 2 | `$0AB8` | jump if counter `$0261` = 0 |
| `$52` | 2 | `$0AC6` | jump if counter ≠ 0 |
| `$60` | 1 | `$0AD4` | counter = arg |
| `$61`/`$62` | 0 | `$0ADD`/`$0AE7` | counter +1 / −1 |
| `$70-$8F` | 0 (+2) | `$0935` | noise note: noise clock = byte & `$1F` (slid if `$E5` set), then duration and gate:velocity |
| `$90-$9F` | 0 | `$08BF` | voice volume `$0321` = `$18B0[byte & 15]` |
| `$B0` | 2 | `$182A` | ADSR1 = arg1 \| `$80`, ADSR2 = arg2 (keys on) |
| `$B1-$B7` | 1 | `$0915` | DSP voice register (byte & 7) = arg |
| `$C1`/`$C2` | 0 | `$095C`/`$0965` | noise on / off for this voice |
| `$C4` | 5 | `$096E` | echo: EDL, EFB, EVOL L, EVOL R, FIR set (`$185B` + 8n) |
| `$C5`/`$C6` | 0 | `$09B0`/`$09C6` | echo on / off for this voice (first on applies the EVOL targets) |
| `$C8` | 3 | `$09CF`→`$176C` | portamento: delay, steps, target note |
| `$CA` | 0 | `$09D8` | portamento off |
| `$C9`,`$CC`,`$CD`,`$CE` | 0 | `$09D5`,`$09E3`,`$09E6`,`$09E9` | no operation |
| `$E0` | 1 | `$09EC`→`$09F5` | pan = arg & `$1F` (0-20, 10 centre); bits 7/6 invert left/right |
| `$E1` | 1 | `$0A06` | fine tune `$02A0` |
| `$E2` | 2 | `$0A69` | pan slide: steps, target |
| `$E3` | 2 | `$0A88` | voice volume slide: steps, target |
| `$E4` | 1 | `$0A0F` | instrument = sample id (keys on) |
| `$E5` | 2 | `$0926` | noise clock slide: steps, target |
| `$E6` | 1 | `$0A4D` | voice volume `$0321` |
| `$E7` | 2 | `$0A5B` | DSP register arg1 = arg2 |
| `$E8` | 3 | `$0D7F` | vibrato: delay, rate, depth |
| `$E9` | 0 | `$0D90` | vibrato off |
| `$EA` | 1 | `$0DA0` | vibrato fade-in steps |
| `$EB` | 0 | `$0BB3` | leave pattern mode |
| `$EC` | 3 | `$180F` | tremolo: delay, rate, depth |
| `$ED` | 0 | `$1820` | tremolo off |
| `$F0` | 0 | `$0AF1` | loop point = here |
| `$F1` | 0 | `$0B00` | repeat start (flag `$02E0` = 1) |
| `$F2` | 0 | `$0B14` | repeat exit: flag 0 → continue after `$F3` |
| `$F3` | 0 | `$0B28` | repeat end: flag −1, back to `$F1` (so `F1 a F2 b F3` plays a b a) |
| `$F4` | 2 | `$0B4A` | call address (one level, return in `$0621`) |
| `$F5` | 0 | `$0B69` | return |
| `$F6` | 1 | `$0B78` | group volume |
| `$F7` | 2 | `$0B8A` | group volume fade: steps, target |
| `$F8` | 0 | `$0BD4` | end of track (voice off) |
| `$F9` | 2 | `$08DF` | tempo slide: steps, target |
| `$FA` | 1 | `$08CD` | tempo |
| `$FB` | 0 (+2) | `$0D41` | repeat the current note: duration, gate:velocity |
| `$FC` | 1 | `$0D76` | voice transpose `$02A1` |
| `$FD` | 2 | `$0D29` | rest: duration, one ignored byte (keys off) |
| `$FE` | 0 | `$0BBC` | pattern mode |
| `$FF` | 0 | `$0BC5` | jump to the loop point (in a pattern: return) |

Every other byte `≥ $50` is a no-op (`$08BC`, `JMP $084C`). Slides divide
an 8-bit difference by the step count into a signed 8.8 increment
(`$1798`).

Drum kit `$1D20` (sample, pan, echo, note): 0 `02 0A 00 30`, 1 `05 0A 00
30`, 2 `07 0A 00 30`, 3 `01 0A 00 30`, 4 `06 0A 00 30`, 5 `07 0A 00 30`,
6 `03 04 00 33`, 7 `03 08 00 2F`, 8 `03 0C 00 2A`, 9 `03 10 00 27`, 10 `04
0A 00 30`.

Gate table `$187B`: `08 11 19 22 2A 33 3B 44 4C 55 5D 66 6E 79 7E 7F`.
Pan curve `$188B`: `00 02 06 0E 1A 2A 3C 52 68 82 A2 BC CE DC E6 EE F4 F8
FA FD FF`.

### Instruments and samples

`$E4 id` (and a drum) looks up the id in the 6-byte records from `$1E80`
(`$126A`), taking the **first** match; its index is the SRCN. So the
effect set's samples are SRCN 0-10 and a song's are 16 up, except that a
song sample also present in the effect set (ids 1, 10, 25 where used)
plays the effect set's copy. Record: id, ADSR1, ADSR2, GAIN, multiplier
high, low (`$0A1D`).

28 samples (`um_spc.py --list`); all ADSR1 `$FF`, GAIN `$B8`:

| Id | Bytes | Loop | ADSR2 | Mult | Id | Bytes | Loop | ADSR2 | Mult |
|----|------|------|-------|------|----|------|------|-------|------|
| 1 | 936 | end | E0 | 03D0 | 15 | 1035 | 954 | E0 | 0240 |
| 2 | 2250 | end | E0 | 03D0 | 16 | 1854 | 1251 | E0 | 0220 |
| 3 | 1971 | end | E0 | 03D0 | 17 | 252 | 243 | E0 | 0100 |
| 4 | 1413 | end | E0 | 03D0 | 18 | 1143 | 1107 | EE | 0400 |
| 5 | 927 | end | E0 | 03D0 | 19 | 1170 | 927 | EE | 02B0 |
| 6 | 936 | end | E0 | 03D0 | 20 | 1125 | end | E0 | 03D0 |
| 7 | 2808 | 1611 | ED | 03D0 | 21 | 2187 | end | E0 | 0310 |
| 8 | 936 | 855 | E0 | 0900 | 22 | 2889 | end | E0 | 0310 |
| 9 | 2592 | 9 | E0 | 0240 | 23 | 2340 | end | E0 | 0310 |
| 10 | 360 | 342 | F6 | 0200 | 24 | 315 | 9 | E0 | 0080 |
| 11 | 1944 | 909 | E0 | 0240 | 25 | 36 | 18 | E0 | 03F0 |
| 12 | 2457 | 1764 | F1 | 0240 | 26 | 45 | 9 | E0 | 0400 |
| 13 | 945 | 909 | F2 | 0400 | 27 | 45 | 9 | E0 | 0400 |
| 14 | 963 | 945 | F1 | 0200 | 28 | 522 | 9 | E0 | 0980 |

"end" = the loop offset equals the size (the directory's loop address
points past the data; whether the last block's BRR flags loop was not
read).

### Songs

The effect set (command 3 param 1) carries samples 20 22 28 27 10 25 21 23
24 1 26 and the 26 effect sequences.

| Song | Samples | Tempo | Loop (steps) | Played by |
|------|---------|-------|--------------|-----------|
| 1 | 2 5 6 7 3 4 8 12 13 14 16 9 19 11 25 | 27 | 4879 | field byte 5 (`80:8571`): fields `0B 0C 0D 36 37 38` |
| 2 | 2 5 1 6 7 3 8 12 19 16 15 18 25 | 28 | ~4640 | fields `10 25 26 2B 31 32 33 34 35 3B` |
| 3 | 8 12 14 16 9 25 | 31, then `$FA 20` | 409, voice 0 only | `82:DC97` in `82:DC3A`, reached from `80:85BB` when the play counter `$025A` borrows |
| 4 | 2 5 6 7 3 4 8 12 16 9 19 25 | 28 | 4761 | fields `00 01 02 05 08 09 14 16 27 2E 3C` and the 15 fields that share record 0 |
| 5 | 2 5 1 6 7 3 8 12 14 15 18 25 | 25 | 1057, voice 0 only (the rest end at step 961) | title, `80:EC16` |
| 6 | 2 5 6 7 3 8 15 10 12 13 16 17 25 | 27 | 4735 | fields `2A 2C 2D 30 3F` |
| 7 | 2 5 1 6 7 3 8 9 10 12 13 16 25 | 31 | 5503 | fields `03 04 06 07 0A 0E 0F 12 1C 24 2F 3D` |
| 8 | 2 5 6 7 3 8 10 12 17 9 18 25 | 23 | 4831 | fields `28 29 39 3A 3E` |
| 9 | 8 25 | 25 | — | all eight voices disabled (silence); no caller (below) |
| 10 | 8 25 | 25 | — | all voices disabled (voice 0's track is a rest loop); no caller (below) |

The field music byte is also sent by `80:88A9` and `80:88DD` (the latter
after the attract-demo selection `80:88B2`). Loop lengths are the step of
each voice's first `$FF` (`um_seq.py`). Songs 1-8 open with a `$C4` echo
set-up on voice 0.

**Songs 9 and 10 have no caller.** Command 2 gets its parameter only at
`80:88FA` (0) and `80:8959` (`80:8907`'s A AND `$3F`, `80:8909`). A search
of the whole ROM for the stores to `$1900`/`$1902` and for every way into
`80:8907` (`JSL`, `JML`, `JSR`, `JMP`, `LDY #$8906` for the `80:8A04`
trampoline, the address as data) finds only the code in the listing, and
the five call sites pass 5 (`80:EC13`), 3 (`82:DC94`) or field byte 5
(`80:8571`, `80:88A2`, `80:88D6`). The field number is always one the game
made: 0 (`80:84F9`, `80:851D`), a next-field byte `$21-$24` (`80:85E1`,
`80:860F`), the demo table (`82:AA8E`) or a saved replay's word `+$0C`
(`80:8879`, `80:88B8`), which `82:C5FE` copies from the recording ring,
where each field's recording starts with `$2000` \| `$025B` \| (`$0204` bit 0
<< 12) (`82:C46C-C486`, from `80:8580` → `82:C5BC`); the remaining writer,
`80:8511`, takes `80:8840`'s middle row, which docs/disasm.md finds
unreachable. All are below `$40`, and byte 5 of the 64 records is 1, 2, 4,
6, 7 or 8. Through `80:9089` only the field numbers `$52` (song 10), `$AF`
and `$C1` (song 9) would read a 9 or 10.

### Effects

Request r (`80:8968`) → effect `80:89C9[r]`, priority `80:89A9[r]`:

| r | Effect | Prio | Callers |
|---|--------|------|---------|
| `$01` | 1 | 10 | `80:C0AA 80:C3C3 80:C439 82:97D4 82:988F` |
| `$02` | 2 | 10 | `80:C4E1` |
| `$03` | 3 | 10 | `80:BFD6 80:C645` |
| `$04` | 4 | 10 | `80:BFA9` |
| `$05` | 5 | 20 | `80:9156` |
| `$06` | 6 | 20 | `80:9186` |
| `$07` | 7 | 18 | `81:9BF2` |
| `$08` | 8 | 18 | `80:922B 80:925F 81:9D5D` |
| `$09` | 9 | 18 | `80:A85D` |
| `$0A` | 10 | 18 | `80:A86B` |
| `$0B` | 11 | 14 | `81:D3DE` |
| `$0C` | 12 | 14 | `81:BA2E` |
| `$0D` | 13 | 15 | `81:C7CC 81:CC64` |
| `$0E` | 14 | 10 | `81:A25F 81:A342 81:AAB3 81:B522 81:B7D4 81:B9DB 81:BD3D 81:C2F9` |
| `$0F` | 15 | 11 | `81:B102 81:BD9F 81:BEF8` |
| `$10` | 16 | 10 | `81:A11C 81:B001 81:B3DC` |
| `$11` | 17 | 11 | `81:BBEB` |
| `$12` | 18 | 10 | `81:B920` |
| `$13` | 19 | 12 | `81:C40C 82:972A` |
| `$15` | 21 | 12 | `82:8DBF 82:8DD3` |
| `$16` | 22 | 20 | `80:E9C0` |
| `$17` | 23 | 20 | `80:E9D3` |
| `$18` | 24 | 20 | `80:EAD8 80:EB1E 80:EFCA 80:F01B 82:B45A 82:B99B 82:B9F8` (pause/resume, title menu) |
| `$19` | 25 | 21 | `80:E924 80:EB87 80:EFAF 82:B384 82:B490 82:BA03` |
| `$1A` | 26 | FF | `80:87F1 82:CD3F` |
| `$1B` | 26 | 18 | `80:9780 81:9C0D 81:9C50` (only while request 8 is pending) |

Requests `$00`, `$14`, `$1C-$1F` (effect 26, 20, 26) have no caller.
Effect 26's two voices end at once: it is "stop effects" (it ends the
active effect voices through `$0E3D`). What each effect *is* in play is for
the routines that request them.

The event lists are in `um_seq.py --dump sfxN`; effect 8 (54 notes, 2313
ticks before its loop) is the long one, the rest last 31-408 ticks.

## Verification

`mesen/audio_probe.lua` (no input, power-on to frame 1300, title and song
5) via `tools/mesen_run.py`; outputs in `../ref/audio/`.

- **RAM image**: SPC RAM at frame 1200 against `um_spc.py --song 5`
  (`--compare`) over every region the uploads write (36012 bytes: driver
  chunk, drum kit, effect and song sequences, all 23 samples, both
  directories, both instrument tables, the pattern-table pointers): 2
  bytes differ, `$087F/$0880`, the operand of the `JMP` the driver patches
  at `$0875/$087B` for every command dispatch. `$0700-$0712` read zero, as
  the init reading predicts.
- **Notes**: the probe sums T0OUT reads (the driver's own tick count) and
  logs KON, SRCN and PITCH writes. `um_seq.py --check-log`: 307 key-ons
  in 15 s; voice 307/307, SRCN 307/307, pitch 307/307 (the six at step 1
  are keyed by `$B0` with no pitch written, 0 in both). Ticks after the
  median offset: 166 exact, 135 within ±1 (T0OUT batching and the unknown
  accumulator phase), and the six step-1 key-ons at −11: the first T0OUT
  read after the upload returns the ticks that passed during it without
  extra steps, as `$07C2-$07CD` predicts.
- Tick rate: 246 ticks between frames 435 and 465 = 2.03 ms per tick.
- **Command stream.** `audio_probe.lua`'s write callback on `$2140` never
  fired because it names `$00:2140`: the routines write `$1D:2140` (DB =
  `$1D`, Entry points) and Mesen 2 matches a callback on the full 24-bit
  address. `mesen/cmd_probe.lua` has write callbacks on
  `$00:2140-2143`, `$1D:2140-2143` and `$80:2140-2143`; exec callbacks at
  `$1D:80DA` (each command: `$1900`, `$1902`, `$1906`, `$1A00`, the `JSL`
  site from the stack), `$1D:8137` (upload taken), `$1D:8181` (echo
  accepted) and `80:8968`, `8987`, `8996`, `89A7` (effect requests); SPC
  exec callbacks at `$0E07` (what the dispatcher saw: `$1D`, `$1E`),
  `$0E58`, `$0BE0`, `$0F02`, `$0F74`, `$15E6`, `$15F3` and `$1266`. Runs
  from power-on with no input (3400 frames: title, attract demo, title) and
  with `test/input/field0_play.txt` (2600 frames; and forced into the
  ending at frame 1800 by `$025B` = `$26` and `$0202` \|= `$C000`, the exit
  `80:A8FB` sets, with `$0270` = `$0CF0` once the credits start); logs in
  `../ref/re-audio/audio/cmd_*.txt`. Banks `$00` and `$80` saw no write,
  bank `$1D` all of them: 17927 for the reset's command 3 (with the effect
  samples), 3525 for each later command 3, 24503 for song 5, 33187 song 4,
  12763 song 3, 6 for a command 1 or 4, 4 for a command 2 that sends
  nothing. The stream: reset 3/1, 2/0 (no upload, nothing dispatched);
  title 4/9 (`80:EDD6`), then 3/1, 2/5 with no fade (`$1A00` bit 15 clear);
  demo or field start 4/1, the 16-step fade (`$0F02` to `$15E4`: 154 ticks
  at tempo 25, where 16 steps from an unknown accumulator phase take
  154-164), 3/1, 2/n; one command 1 the frame after each request taken
  (`80:8161`); the ending 4/3 at `82:D061` (1160 ticks: 127 steps at tempo
  28), 3/1 and 2/0 at `80:86F5` with `$1906` = 0, song 3 with no fade; back
  at the title after a song, 4/9 and a lost 4/1 (Open questions).

## Open questions

- **A command 4 right after a command 4 can be lost.** The title set-up
  sends command 4 parameter 9 or 10 (`80:EC10` → `80:EDBA`) and at once
  `80:8907` for song 5 (`80:EC16`), which starts with command 4 parameter
  1 whenever `$1A00` bit 15 is set: every return to the title after a song
  (attract demo, game over, leaving the replay menu after a replay).
  `9D:817C` accepts any `$2140` equal to the command number, but outside
  an upload (`$0FD3` on) the driver rewrites its echo only at `$0E3A`, once
  per pass of its main loop, and when a tick is due the pass runs a whole
  step and `$10F2` before it reads port 0 again (`$07AD-$07FE`). If the
  second handshake comes before that read, the first command's echo 4
  satisfies it, `9D:818C` zeroes the ports and the driver never sees the
  fade: `$2143` bit 2 is never set, `80:892F` does not wait and song 5
  starts at once; the 65816 side still clears `$1906` (`9D:81B1`). Mesen lost it both times it came up (command stream: frame
  2609 of the no-input run, the echo accepted with the SPC at `$1398`; frame
  2977 of the ending run, at `$1397`). Whether the console always loses it
  depends on where the SPC700 is in its pass, which the code does not fix.
  The port follows Mesen (decision A8, 2026-11-22): `src/snes/apu.c` drops
  the driver part of a command 4 sent in the same frame (`$0200`) as a
  command 4 before it (docs/audio-port.md "Commands").

## WRAM (for docs/wram.md)

| Address | Size | Meaning | Evidence |
|---------|------|---------|----------|
| `$0270` | 2 | in the ending: credits counter, +1 every second frame from 0; at `$0D00` the music fade (command 4 parameter 3), at `$0D78` the end of the loop | `82:CFE2`, `82:D053-D073` |
| `$0274` | 2 | in the ending: + `$80` per frame; a carry into its high byte steps `$0270` | `82:CFE5`, `82:D040-D051` |
| `$1840-$18FF` | | the other sound context (swapped with `$1940-$19FF`) | `9D:8217` |
| `$1860` | 2 | song context sample load address (end of the effect samples) | `9D:80CD`, `9D:81EE` |
| `$1900` | 2 | sound command | `9D:80F1` |
| `$1902` | 2 | sound command parameter | `9D:8150` |
| `$1906` | 1 | last song uploaded (0 after a fade) | `9D:8135`, `9D:81B1` |
| `$1908` | 1 | mono flag mirror (command 4 param 9/10) | `9D:81B5`, `9D:81BB` |
| `$190A` | 1 | upload handshake counter / current command | `9D:80F5`, `9D:8314` |
| `$190C` | 2 | next free sample slot | `9D:849C`, `9D:85D4` |
| `$190E-$1919` | | bank pointer scratch | `9D:826F`, `9D:84F2` |
| `$191A` | 1 | sample id being uploaded | `9D:84D5` |
| `$191C` | 2 | sample base word (`$0010`) | `9D:854C`, `9D:869B` |
| `$1921` | 2 | 1 = song context in `$19xx` | `9D:8206`, `9D:81FF` |
| `$1923/$1925` | 2 | slot-15 sample end, swapped per context | `9D:8575`, `9D:822D` |
| `$1940-$195F` | 2×16 | loaded sample ids | `9D:857F` |
| `$1960-$197F` | 2×16 | sample load addresses | `9D:8458`, `9D:857A` |
| `$1980-$199F` | 2×16 | sample sizes | `9D:8569` |
| `$19A0-$19BF` | 2×16 | kept-sample marks during an upload | `9D:83AD` |
| `$19C0-$19FF` | | requested sample list (two copies) | `9D:8376-8378` |
| `$1A00` | 2 | current song (low 6 bits), bit 15 set (clear: the next `80:8907` skips the fade), bit 14 mono | `80:8942`, `80:EFC1`, `80:8910-8913` |
| `$1A04` | 2 | priority of the pending/last effect request | `80:899D` |
| `$1A06` | 2 | effect request: bit 15 pending, low byte request | `80:89A4`, `80:814A` |
