# Disassembly notes

Addresses are SNES `BB:AAAA`. The ROM is LoROM FastROM; code runs in banks
$80-$9D (the listing prints bank $1D for `JSL $1D8000`-style long calls,
which is the slow-ROM mirror of $9D). File offset = `(bank & $7F) * $8000 +
(addr - $8000)`.

Listing: `python3 tools/dis65816.py <rom> --entries tools/um_entries.txt
--out build/um.lst --report build/um_routines.txt`; look-ups with
`tools/lst.py`. Nothing below is from emulator observation unless marked
**verified** with the script that checked it.

## Vectors

| Vector | Points to | Code there |
|--------|-----------|------------|
| native NMI `00:FFEA` | `00:FFA1` | `JML 80:81AC` |
| native IRQ `00:FFEE` | `00:FFAC` | `JML 80:8433` |
| emulation RESET `00:FFFC` | `00:FFA5` | `SEI; CLC; XCE; JML 80:8000` |
| all others | `00:FFA0` | `RTI` |

## Reset (80:8000)

1. `80:8000-8024`: native mode, `REP #$30`, S = `$1FFF`, DB = $80.
   `$4200`, `$420B`, `$420C`, `$420D` cleared; `$4209/$420A` = `$0106`
   (V-IRQ line 262).
2. `80:8026-803F`: compares 8 bytes at `$0208` with the ROM signature at
   `80:845C`; both paths call `82:C3BD` (open question: why the branch
   exists if both sides call the same routine — the branch targets differ
   only in the following `BRA`).
3. `80:8040-806D`: clears WRAM `$7E:0000-17FF`, `$7E:1A02-7FFF` (so
   `$1800-$1A01` survives: the sound driver's work area, see below) and all
   of `$7F`.
4. `80:806F-807B`: writes the signature to `$0208`.
5. `80:807D-8089`: clears VRAM (`$8000` words through `$2118`).
6. `80:808B-80B3`: builds the task contexts (see Kernel).
7. `80:80B6`: `JSL 9D:8000` — SPC700 upload (see Sound).
8. `80:80BC-80C5`: clears `$1A00/$1A04/$1A06`, `JSL 80:88E5` (two sound
   commands: `$1900=3,$1902=1` then `$1900=2,$1902=0`).
9. `80:80C9-80DC`: `$021C`, `$210C`, `$0201` cleared; `$4200=$81` (NMI +
   auto-joypad); `CLI`.
10. `80:80DD-80E5`: `$024A = $FFFF`; falls into the kernel loop.

`82:C3BD` sets `$7E:B000/B002 = $FFFF`, `$7E:AFFC/AFFE = 0`.

## Kernel (80:80E8)

A round-robin cooperative scheduler of four tasks, one slice each per video
frame.

- **Contexts** (`80:808D-80AE`): for n = 0..3, a 64-byte stack at
  `$1E38 + $40*n`; the initial frame holds P=`$00` (native, 16-bit A and X),
  D=`$0000`, DB=`$80` and an RTL address of `$80:8196`. `$1F00+2n` holds
  each task's saved S.
- **Task entry points:** new tasks resume at `80:8197`, the idle loop
  (`JSL 80:8178; BRA 80:8197`). Reset replaces task 0's return address
  (`$1E3D = $84DE`), so task 0 starts at **`80:84DF`**, the game's top
  level.
- **Frame loop** `80:80E8`:
  1. waits for the NMI frame counter `$0200` to change (`80:80EA-80F0`);
  2. waits for auto-joypad read to finish (`$4212` bit 0, `80:80F2-80F7`);
  3. reads pads 1 and 2 (`$4218`, `$421A`) into `$0240`, `$0242`: the
     high 12 bits as read, plus bits 6 and 14 shifted into bits 7 and 15,
     plus `$4016` bit 0 / `$4017`-via-XBA bit 0 ORed into the low byte
     (`80:80FB-8131`); copies both to `$024C`, `$024E`;
  4. if `$1A06` bit 15 is set, clears it and issues sound command 1 with
     parameter `80:89C9[$1A06 & $FF]` (`80:8140-8161`);
  5. runs tasks 0..3 in order (`80:8165-8177` switches in; `80:8178` —
     **yield** — switches out: saves S into `($1F10)`, restores the kernel S
     from `$1F12`, next slot, `80:818D-8192`). After slot 3 it jumps back to
     step 1.

A task calls `JSL 80:8178` to give up the rest of the frame. Game code is
therefore written as straight-line loops with a yield per frame, and the
game's frame rate is the NMI rate unless a task runs long.

## NMI (80:81AC)

Saves A, D, DB, X, Y; D=0, DB=$80; acknowledges `$4210`; `INC $0200`. If
`$0201` bit 7 is clear, only bit 6 is tested (`80:819D`): set →
`80:83D8` (re-arm and exit), clear → plain exit. Otherwise it uploads:

| Step | Code | Transfer |
|------|------|----------|
| OAM | `80:81C6-81E4` | `$2102=0`; DMA ch.1 mode 0 → `$2104`, from `$00:1BE0`, `$0220` (544) bytes |
| VRAM queue | `80:83EC` | 7-byte entries from `$0280` (size, VRAM address, 24-bit source) until size 0; `$2115=$80`; queue reset (`$02F2=$0280`) |
| `$0226` | `80:81EC-8247` | if bit 15 clear: set it (v = value OR `$8000`); 4× `$60`-byte transfers to VRAM `$0010/$0110/$0210/$0310`, source `$7E:6000` when v = `$FFFF`, else `$8F:v` |
| `$0228` | `80:824A-827D` | same flag; 2× `$40` bytes to `$0400/$0500` from `$99:(v+$5049)` |
| `$022A` | `80:8280-82B3` | same flag; 2× `$40` bytes to `$0420/$0520` from `$9B:(v+$59AF)` |
| `$022C` | `80:82B6-82DD` | same flag; `$20` bytes to `$0100` from `$9B:(v+$59AF)` |
| `$0220`/`$0222` | `80:82E0-833D` | `$10`-byte transfers from `$00:1000`, VRAM addresses stepped from `$0040` |
| `$0201` bit 4 | `80:8340-837B` | three transfers from `$00:0300` to `$05F6`, `$05A7`, `$05B8` |
| CGRAM | `80:837E-83AB` | if `$0238` ≥ 0: `$2121=$0238`; DMA mode `$00`→`$2122`, from `$7E:5200+2×$0238`, `2×$023A` bytes; sets `$0238` bit 15 |
| Scroll | `80:83AE-83C4` | `$210D ← $0210,$0211`; `$210E ← ($0212)-1` low, then high byte |
| OAM address | `80:83C7-83CD` | `$2102/3 ← $0236 | $8000` |
| HDMA | `80:83D2-83D5` | `$420C ← $021C` |
| Exit | `80:83D8-83EB` | `$4200=$A1` (NMI, V-IRQ, auto-joypad), `$2100=$0F` |

The table rows are read from the code; what each game-side buffer holds
is open until the routines that fill them are read.

## IRQ (80:8433)

`$4211` acknowledged; `$4200=$81` (V-IRQ off); latches the H/V counters
(`$2137`) and polls `$213C` until its low bit is clear (`80:843F-8451`),
then `$2100 ← $0BC0` and returns. Its purpose is the water shimmer, and
the writers of `$4209`/`$0BC0` establish when it fires: `80:E65C`, every
frame of play, toggles `$0202` bit 0 and sets `$0BC0 = $0A` on odd frames,
or on even frames `$0BC0 = 8` with `$4209` (the V-IRQ line) = `$0BB2 −
$0212` — the water line on screen — or `$0106` once that reaches `$DF`
(`80:E66A-E6E5`). So below the water line the brightness alternates
between 8 and 10 at 30 Hz, which is how the port draws it rather than with
colour maths (docs/gfx.md "Water"). `80:801C` sets V-IRQ to line 262 at
start-up.

## Register setup (80:84B4)

Two lists of (register offset, value) pairs, ended by a negative offset:
PPU `$2100+` from `80:8464`, CPU I/O `$4200+` from `80:84AB`.

- PPU: `$2100=$8F` (forced blank), `$2101=$00`, `$2105=$29`, `$2106=$00`,
  `$2107=$41`, `$2108=$3C`, `$2109=$04`, `$210B=$40`, `$210C=$00`,
  `$210D-$2114` (scroll) written `00,00` / `FF,FF` pairs, `$2123-$2125=0`,
  `$212C-$2131=0`, `$2133=0`.
- CPU: `$4200=0`, `$420B=0`, `$420C=0`, `$420D=$01` (FastROM).

`$2105=$29`: BG mode 1 with the BG3 priority bit (bit 3). Bit 5 is also
set; its meaning is open. This is only the starting state; each scene's own
`$2105` writes are what matter.

## Sound interface (9D:8000)

- `JSL 9D:8000` → `9D:8008`: clears `$1840-$19FF` (`STZ $183F,X` for X =
  `$01C0..1`), waits for `$2140/$2141 = $BBAA`, then uploads blocks listed
  from `9D:8808` (IPL protocol).
- `JSL 9D:8004` → `9D:80DA`: the command entry. DB=`$9D`, D=`$1900`;
  command in `$1900` (0 = none), parameter in `$1902`; command 1 →
  `9D:814E`. The full dispatcher is Phase 7 work (`docs/audio.md`).

## Decompressor (80:8F34)

Input: `$80-$82` source pointer (bank in `$82`), X = destination offset in
bank `$7E`. Uses `$88` (flag byte, 8 flags per byte, MSB first), `$C0-$CF`
(16-byte history, index `$92`), `$90` (output position), `$86` (bytes until
the callback). A set flag branches to `80:8F9E` (back-reference path, not
yet read); a clear flag copies a literal to `$7E:[$90]` and into the
history. When `$86` reaches 0 the routine calls through the 24-bit pointer
at `$83` (`80:8F88-8F8F`, return to `80:8F91`; same at `80:8FFF-9006`).
Callers: `80:AFB0`, `80:B000`, `80:B019`.

`80:8F18`: A = index → Y = word `81:8000[2A]`, X = word
`81:8000[2A+$200]` (both indices masked to `$07FE`): two parallel 512-entry
word tables. Callers: `80:A3DB`, `80:C714`, `81:9CDD`, `81:EA4A`.

## Actors (81:9AC3)

Slots are `$2A` bytes apart (`81:9AB9-9ABE`). Per slot: words `$00-$0A`
copied to `$A0-$AA`; if `$18,X` ≠ 0 → `81:9C3F`, else the handler pointer
`$1A,X` is called (`JSR ($0000,X)` with X = the pointer, `81:9AE2-9AEC`)
unless `$A0` bit 11 is set. Handler addresses are data, so they are added
to `tools/um_entries.txt` as the tables that store them are found.

## Top level (task 0, 80:84DF)

1. `80:84DF-84F4`: `$0254/$0255` set, register setup `80:84B4`, `JSL
   82:D9BD`, register setup again.
2. `80:84FC` loop: `JSR 80:EBC6` (title, below) returns a word A. Low byte
   0 → `$025B=0` and play (`80:851B`); bit 15 set → `80:88B2` and back to
   the title; otherwise `80:8840`, and if that returns carry set, `$025B =
   A` low byte and play.
3. `80:8522-854E`: `80:8A2B` (forced blank, NMI uploads off), `$0204 =
   $8000`, `$0257 = 0`, `$0259 = $1000`, `$0252 = $0708`, or `$012C` with
   `$0204` bit 10 set when the title's result was negative; `JSL 82:C57A`.
4. `80:855A-85B6`, once per pass: `80:87F6`, `81:EC81`, `80:E49A`,
   `80:E788`, `80:E501`, `80:8A81`, music = field byte 5 (`80:8571-8578`),
   `82:CAA4`, `82:C5BC`, `80:86FC`, `80:8BE7`. If `$0202` bit 14 is set →
   `80:85C2` (exit taken, below). Otherwise `82:C53D`, `$0252 -= $14`
   (floor 0), BCD `$025A -= 1`; repeat while no borrow. On borrow `$025A=0`,
   `JSL 82:DC3A`, back to the title loop.
5. `80:85C2`: `82:C51F`; next field = field byte `$21 + ($043B & 3)`
   (`80:85C8-85DC`); `$FF` → `80:8618` (not yet read), else `$025B =` that
   field.

Which of these passes are "a field" and which are menus is open until
`80:87F6` and `81:EC81` are read.

## Title (80:EBC6)

Setup: `80:87F6`, `$0201` bit 4 off, `80:E49A`, `80:E501`, VRAM queue
flush, `$021C=$20`, `81:EC72`, `80:EC60` (BG setup: 32 colours from
`80:EF01` into the CGRAM shadow `$5200`, BG scroll registers zeroed, VRAM
fill), `80:8A81`, `80:8A11`, `$212C=$07`, `$0202=$0204=$0250=$0270=$0274=
0`, `$0272 = 1500`, `80:EDBA`, music 5.

Loop `80:EC1A`: NMI uploads on for one yield, off again; `INC $0250`;
`80:8BC0`, `80:EF41`, `81:D361`. If `$0202` bit 15 is clear, `DEC $0272`;
at 0, `$0270 = $FFFF`. Exit test `80:EC4D`: returns when `$0270` ≠ 0; if
`$0274 = 100` the result gets bit 15. Where `$0270` is set other than the
timeout, and what 100 in `$0274` means, are open.

## Attract demo selection (82:AA9A)

Reached when the title returns bit 15 (timeout): `80:84FC` → `80:88B2` →
`JSL 82:AA9A`.

1. `82:C1E5` validates save RAM: 8 bytes at `$70:0000` must equal
   `82:C308` (`B3 D0 CA D7 56 33 2E 30`, half-width katakana ウミハラ then
   `V3.0`) and the word sum of `$70:0000-07FF` must be 0; carry = valid.
   Valid → `$0272 = 0`; invalid → `82:C310`.
2. `81:D361` (random number, below); the 16-bit result is byte-swapped
   (`XBA`) and written to `$4204/$4205` as the dividend; the divisor
   `$4206` is `min($0272 + 3, 255)`; the 16-bit remainder is read from
   `$4216` after `PHA/PLA/NOP/NOP` (`82:AAAE-AACE`).
3. Remainder < 3 → built-in demo from the 4-byte table at `82:AA8E`:
   word → `$0262`, byte → `$0264`, `$0265 = 1`, byte → field
   (`82:AAD7-AAF8`). Otherwise `82:C73E` walks the save-RAM list from
   `$70:000A` (word links, 0 ends) to the chosen saved replay.

| Remainder | `$0262` | `$0264` | Field |
|-----------|---------|---------|-------|
| 0 | `$FF4F` | `$8D` | `$00` |
| 1 | `$9BB6` | `$9C` | `$03` |
| 2 | `$FFB0` | `$95` | `$27` |

Back in `80:88B2`: `$025B` = field, `$0204 = $8300 | (bit 12 of the
result → bit 0)`.

**Verified** (`mesen/title_probe.lua`, no input, fresh save RAM): the
title's `$0272` counts down from 1500 starting at frame 360; around frame
1900 `$0204 = $8300`, `$025B = $27`; the demo returns to the title near
frame 3000.

## Pad input

**Kernel read** (`80:80FB-8131`, every frame before the tasks run):
`$0240 = ($4218/$4219 & $FFF0)`, then the Y bit (`$4219` bit 6) is ORed in
as A (`$0080`) and the X bit (`$4218` bit 6) as B (`$8000`); `$4016` bit 0
is ORed into bit 0. Pad 2 (`$421A/$421B`, `$4017`) goes to `$0242` the same
way. So in the game's pad word Y acts as A and X acts as B.

**Per-frame source** `80:8B34` (called from the title loop `80:EC31` via
`80:8BC0`, and from the play loop):

- `$0202` bit 8 set → no change to `$0240`.
- `$0204` bit 8 set → **playback** (`80:8AEB`).
- else, if `$0262` ≥ 0 → **recording** (`80:8B49`).
- then `80:8BC0`: `$0244 = $0240 AND $0248`, `$0248 = NOT $0240` (new
  presses, pad 1); `$0246/$024A` the same for pad 2.

**Record format** (both directions): 2 bytes, buttons then frame count.

| Buttons bit | Pad bit | Button |
|-------------|---------|--------|
| 7 | `$8000` | B |
| 6 | `$0080` | A |
| 4 | `$0020` | L |
| 3 | `$0800` | Up |
| 2 | `$0400` | Down |
| 1 | `$0200` | Left |
| 0 | `$0100` | Right |

Playback: `$0240 = ((b AND $8F) << 8) OR ((b << 1) AND $A0)`
(`80:8B0F-8B1F`). Bits 5 of the byte and every other button (Y and X
after the kernel's merge, R, Select, Start) cannot be represented.

**Playback** (`80:8AEB-8B31`): the pointer is `$0264:$0262` (24-bit,
through `$80-$82`). `DEC $0265`; when it reaches 0 the pointer advances by
2 (within the bank) and the new record is read: word `$00FF` ends the
demo (`$0202` bit 15 set, pad 0); otherwise `$0265` = count byte. Every
frame `$0240` is decoded from the current record. The table's starting
pointer is therefore 2 bytes before the first record, with `$0265 = 1`.

**Recording** (`80:8B49-8BBD`): into a ring at `$7E:B000` of 2-byte
records indexed `& $07FE`; the same record's count is incremented while
the buttons are unchanged and the count has not wrapped; `$7E:AFFC` /
`$7E:AFFE` are the ring's pointers; `82:C4A1` is called when the ring is
full. Details of the ring management are open.

**Built-in demos** (`tools/um_demo.py`): records start 2 bytes after the
table pointer. Demo 0 (`8D:FF51`, 87 records) and demo 2 (`95:FFB2`, 39
records) run to the end of their bank without a `$00FF` word; demo 1
(`9C:9BB8`, 161 records) ends with one at `9C:9CFA`. Each demo is ended
by something else before its records run out (open: `$0202` bit 15 is set
by another routine).

**Verified** (`mesen/demo_trace.lua`, `mesen/demo_force.lua` choosing the
demo by replacing `$023E` before `82:AAAA`, compared by
`tools/demo_check.py`): every playback frame's `$0240` equals the decode —
demo 0: 1792 frames, demo 1: 3600 frames, demo 2: 856 frames, 0 differ.
Playback began 231-233 frames after `$0204` bit 8 was set (the field's
opening). The random state `$023E` did not change during demo 2.

## Random numbers (81:D361)

16-bit state in `$023E`:
`A = $023E + $8765 (C=0); ROL; XBA; EOR #$BCDE; ROR; ROR; ADC #$1969;
ROR; ADC $023E; $023E = A`. Carry flows between steps exactly as the
listing shows (`81:D363-D378`); the port must reproduce it bit for bit.

Port: `src/um_rng.c`. **Verified** (`mesen/rng_trace.lua`, `umhost
rng-check`): 4000 frames from power-on, 2451 state changes, every one one
draw after the previous state (2449) or two (1); none unexplained. The
title loop draws once per frame (`80:EC37`).

## Music (80:8907)

A = song (6 bits). `$1A00` holds the current song (bit 15 = set). Same
song → nothing (`80:891B`). Otherwise sound command 4 with parameter 1,
wait for `$2143` bit 2 to clear (`80:892F-8935`), then command 3 with
parameter 1 and command 2 with the song number (`80:8937-8962`).
`80:EDBA`: command 4 with parameter 9, or 10 when `$1A00` bit 14 is set.

## Field records (80:9084)

`80:9084`: A = `$025B` (current field), falls into `80:9089`: byte X of
field A's record, where the record address is the word `81:F218[2A]`
(bank $81). Known offsets: 5 = music (`80:8571`), `$21-$24` = next field by
`$043B & 3`, `$FF` = none (`80:85C8`).

Layout from the data: the pointer table at `81:F218` has 64 entries and
ends where record 0 begins (`81:F298`); records are `$25` (37) bytes apart.
49 pointers are distinct; the other 15 field numbers point at record 0
(`81:F298`). Record 0's byte 5 is `$04` and bytes `$21-$24` are `01 01 01
01`. The other 30 bytes' meanings are open.

## Open list

- Game top level from `80:84DF` (`80:84ED` register setup, `82:D9BD`,
  `80:EBC6` loop).
- The back-reference encoding at `80:8F9E`.
- Who sets `$0201` bits 7/6/4, `$0226-$022C`, `$0238/$023A`.
- The IRQ's purpose.
- Unresolved indirect calls listed at the top of `build/um.lst`.
