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
   `V3.0`) and the word sum of `$70:0000-07FF` must be 0; carry **clear** =
   valid (`82:C2B1-C2B6` clears it, `82:C2B7-C2B9` sets it when the sum is
   still wrong after a re-init). Valid → `82:C310` (the saved-replay count,
   see the replay menu below); invalid → `$0272 = 0`, so only the three
   built-in demos can be drawn.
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

## Replay menu (82:AB1E)

The screen the title reaches when its result is neither 0 nor negative:
`80:84FC` → `80:850A` → `80:8840`, which calls `JSL 82:AB1E` (`80:8861`).
It is a save-RAM front end for the demo recorder — it plays, copies,
renames and erases saved replays — and it returns either "nothing chosen"
or a replay for `80:8840` to run.

**Three entries, one shell.** `82:AB17`, `82:AB1E` and `82:AB25` differ
only in the address they put in `X` (`$AD8A`, `$AD77`, `$AD5B`); each
stores it in `$96` (`82:AB2A`) and the shell calls through it once the
screen is up (`JSR ($0096,X)` with X = 0, `82:AC7F-AC82`). The listing
fences `82:AD5B-AD8E` off as data; read from the ROM it is:

| Entry | Body | Menu |
|-------|------|------|
| `82:AB1E` | `82:AD77`: `LDY #$8A10`, `JSL 80:8A04`, `$7E:560A = $8005`, `JMP 82:B5A7` | this one |
| `82:AB25` | `82:AD5B`: `$7E:560A = $0004`; if `$0262` < 0 a message (`82:B303`, block `82:BF5F`, text `BUFFER`); `JMP 82:B5A7` | same menu, one item shorter; called from `80:EBAA` |
| `82:AB17` | `82:AD8A`: `JMP 82:B635` | a separate two-item menu; called from `80:EB93` |

`80:8A04` is a trampoline: it rewrites its own return address so that
`RTS` enters the routine at Y + 1 and the second `RTS` lands on the `RTL`
at `80:8A10` (`80:8A04-8A10`). With Y = `$8A10` it therefore calls
`80:8A11`, which sets `$0201` bit 7, yields, and writes `$2100 = $0F` and
`$0BC0 = $0F` — the second writer of the `$0BC0` value docs/gfx.md lists
for this screen.

**Set-up** (`82:AB2A-AC4C`). The PPU state is the row already in
docs/gfx.md and docs/video-design.md §7; the rest is:

- `$7E:560C = 0` (`82:AB3E`) — the result cell, read by the caller.
- OAM shadow entries blanked to `$E000` (`82:AB42-AB64`).
- CGRAM is dimmed for the duration: every colour is halved,
  `(c >> 1) AND $3DEF`, except the block where `X AND $01E0 = $0020`
  (colours `$10-$1F`), with the originals saved to `$7E:5400`
  (`82:AB6C-AB8B`); `$0238 = 0`, `$023A = $0100` uploads it
  (`82:AB8D-AB99`), then the shadow `$7E:5200` is restored from the copy
  (`82:AB9F-ABAC`) so the exit can upload the original again.
- Menu tiles, queued through `80:8AA4` from bank `$9B`: `$C223` → VRAM
  `$05E0` (`$10` bytes), `$C903` → `$0440` (`$80`), `$C983` → `$04E0`
  (`$40`) (`82:ABB0-ABDB`); `$7E:5400` cleared and sent to VRAM `$0300`
  (`82:ABDC-ABF8`).
- Which HDMA table is used is decided by `$0204` bit 15 (`82:AC09-AC18`):
  set → `80:E595` with BG3 V scroll (`$2112`) = `$6F`, clear → `80:E59C`
  with `$57`. `80:8851` clears `$0204` before the first call and `80:8858`
  sets `$8000` before every later one, so the first visit uses `80:E59C`
  and each return from a replay uses `80:E595`.

**The lists it counts** (`82:AC4E-AC7D`). `82:C1E5` validates save RAM; if
it comes back with carry set the menu is skipped entirely — `$90 = $AEF6`,
message block `82:BF93` (its text contains ASCII `SRAM`) through
`82:B303`, then straight to the teardown (`82:AC53-AC5E`). Otherwise
`82:C310` walks the link list from `$70:000A` (word link at +0, 0 ends)
and leaves `$0272` = the number of saved replays and `$0270` = the last
entry's end offset; `82:C334` walks the recording ring `$7E:B000` from
`$7E:AFFE` and leaves `$0274` = its length, resetting the ring through
`82:C3BD` if the walk reaches `$0200` links (`82:C361`). `$7E:5600-5608`
are then cleared (`82:AC68-AC7D`).

A save-RAM entry, from `82:C73E` with `82:BA76` and `82:C1E5`: +0 link to
the next entry (0 = last), +2 length, +4..+$0A four name words (masked
`$7F7F` at `82:C283-C2A7`), +$0C a word `82:C75E` returns in `$84`, +$0E
the first input record. `82:C73E` takes the entry index in A and returns
`$80` = offset, `$82` = length, `$84` = that word, carry set if there is
no such entry.

**Main loop** (`82:B5A7`). `82:B53D` draws the frame (`82:AE4F`, size
`$1006` or `$1007` by the sign of `$7E:560A`), its title — ASCII `REPLAY`
at `82:BD90` — and the item list; `82:B113` wipes it in. Then, per pass
(`82:B5AF`): `82:B58A` reloads the cursor state, `$94 = $B566` names the
row-text callback, and `82:B3F8` runs one selection. `82:B3F8` returns
A = (window top << 8) | cursor, stored in `$7E:5600` (`82:B5BA`), and Y =
the cursor, or `$FFFF` when B or Start ended it (`82:B481-B494`).

- Y < 0 **or Y = 0** → `82:B5DA`: `82:AEF6` clears `$7E:5500-55FF`,
  `82:B167` wipes out, `RTS`. Item 0 leaves the menu by exactly the path
  B and Start take.
- Y ≥ 1 → X = 2Y and, because `$7E:560A` is negative here,
  `JSR ($B5E4,X)` (`82:B5C5-B5D0`). Afterwards `$7E:560C` < 0 ends the
  menu; otherwise the loop repeats (`82:B5D3-B5D9`).

**Pad.** The menu does its own edge detection from `$0240` and never
reads the kernel's `$0244` (docs/wram.md "Input"). `82:AD8F` is its frame
step: it saves `$80-$8F`, copies `$0240` to `$0276`, uploads the text
buffer (`82:ADDF`: eight `$20`-byte transfers `$7E:5400 + $20n` → VRAM
`$0308 + $20n` through `80:8AA4`), yields at `80:8178`, and restores
`$80-$8F`. Auto-repeat follows: while `$0240 AND $0F00` (any d-pad bit —
the bit table is under "Pad input" below) `DEC $0278`; at 0 those bits are
cleared out of `$0276` with `TRB` and `$0278 = 3`, otherwise `$0278 = $1E`
(`82:ADB7-ADD2`). `82:ADD3` then returns `$0240 AND NOT $0276`, this
frame's new presses — so a held direction repeats after 30 frames, every
3 frames. `$0276` and `$0278` are menu-only cells and are not in
docs/wram.md yet, nor are `$7E:5600-560C` and `$7E:5700-570C`.

Inside `82:B3F8`: Up gives −1 and Down +1 (`82:B42E-B43E`), added to the
cursor `$D0`; reaching the item count `$D4` wraps to 0 and going below 0
wraps to `$D4 − 1` (`82:B43E-B44F`); any change plays effect `$18`
(`82:B457`). The window top `$D2` follows so that cursor − top stays below
`$DA` (`82:B460-B476`). The loop ends on a new press of `$A080` (B, Start
or A, `82:B47C`); B or Start (`$A000`) cancels, A plays effect `$19`
(`82:B48D`). The cursor blinks by writing `$3040` and 0 into the row every
8 frames (`82:B404-B424`).

**The five entries.** `82:B566` is a routine, not a table: index × 2 picks
a word from `82:B580` (five entries: `$BDDD, $BE19, $BDEC, $BDFB, $BE0A`)
when `$7E:560A` is negative, or from `82:B578` (the same four without
`$BE19`) when it is not. The handler is the word at `$B5E4 + 2·cursor`:

| Cursor | Label | Handler |
|--------|-------|---------|
| 0 | `82:BDDD` | none — leaves the menu (`82:B5C1`) |
| 1 | `82:BE19` | `82:BA76` — play a saved replay |
| 2 | `82:BDEC` | `82:BB1D` — copy a recording into save RAM |
| 3 | `82:BDFB` | `82:BC35` — edit an entry's name |
| 4 | `82:BE0A` | `82:BD12` — erase an entry |

The `82:AB25` menu reaches the same three handlers through
`$B5DE + 2·cursor` (`82:B5E0-B5E6`); the item this one adds is cursor 1,
and with it `82:BA76`. What the five labels *say* is open: they are the
game's own glyph codes, drawn by `82:B1A2` (codes below `$60` index the
font directly, `$60` and up get `+$30`, `$80` and up are control codes),
and only Roman text appears as ASCII — `REPLAY` `82:BD90`, `BUFFER`
`82:BD9A`, `SRAM` `82:BDA4`, `FILE NAME` `82:BDAC`.

- **`82:BA76`, play.** Needs `$0272` ≠ 0, else the message at `82:C060`
  (`82:BA73` → `82:BC1E`). `82:B7D2` draws the SRAM list and `82:B7EC`
  picks an entry (its list has two head rows: row 0 cancels, row 1 toggles
  bit 15 of `$7E:5608` and redraws — meaning open — and rows 2 up are the
  `$0272` entries, `82:B7FB-B815`). `82:C73E` resolves the choice and
  `82:B30B` shows a confirmation (block `82:C108`); `$A000` returns to the
  list. Otherwise the demo pointer is set exactly as the attract selection
  sets it — `$0264 = $70`, `$0262 = (entry offset) + $0E`, `$0265 = 1`
  (`82:BACA-BADC`, compare `82:AAF9-AB16`) — and
  `$7E:560C = ($84 AND $1FFF) OR $8000` (`82:BADF-BAE7`), after which the
  menu clears and returns (`82:BAEB-BAEE`).
- **`82:BB1D`, copy from the ring.** `82:B704` draws the BUFFER box and
  `82:B71E` picks one of the `$0274` ring entries (row 0 cancels,
  `82:B72D`); `82:C5FE` writes it into save RAM, walking the link list to
  the end and appending (`82:C5FE-C623`; the record it writes is open);
  the name editor `82:B8E4`/`82:B8F3` then fills the eight name bytes at
  `$7E:5700`, whose cursor is the four nibbles of `$7E:5606`
  (`82:B8BA-B8E3`).
- **`82:BC35`, rename.** Needs `$0272` ≠ 0; the entry's name words
  `$70:+4..+$0A` are copied to `$7E:5700-5706`, with `$82` and `$84` to
  `$7E:5708`/`$570A` (`82:BC50-BC78`), and the same editor runs.
- **`82:BD12`, erase.** Needs `$0272` ≠ 0; picks an entry, confirms
  (`82:B2FB`, block `82:C0BD`, text containing ASCII `START`), then
  `82:C6DB` removes it, `82:C310` recounts and the list is redrawn
  (`82:BD62-BD85`).

Only `82:BA76` writes `$7E:560C`; the other three return with it still 0,
so only "play" ends the menu.

**Sound.** The menu changes no music — `80:8840` never calls `80:8907`
before it — and its only sound is the effect request `80:8968` (A = the
effect index, priority table `80:89A9`, `$1A04`/`$1A06`; docs/wram.md
"Sound"): `$18` when the cursor moves (`82:B457`), `$19` when an item is
taken (`82:B48D`), and the same pair inside the confirmation prompt
(`82:B376-B384`). Music is set only once a replay starts, from field
record byte 5 (`80:88A2-88A9`, `80:9084`, `80:8907`).

**Teardown** (`82:AC85-AD5A`): `$7E:5400` cleared and queued four times
(`$200` bytes each) to VRAM `$0000/$0100/$0200/$0300` (`82:AC97-ACCF`);
the 12 tile slots the menu overwrote restored from bank `$9B`,
`$C203 + $10·b` for each non-zero byte b of `80:E4F5[0..11]`, into VRAM
`$0440` stepping by 8 and jumping `$0480` → `$04E0` (`82:ACD6-AD13`);
`$021C = $E0` (`82:AD19`); HDMA channel 6 pointed back at `$00:0B80`
(`82:AD22-AD2C`); `$2109 = $04` (`82:AD31`); bit 15 cleared in
`$0226/$0228/$022A/$022C` (`82:AD36-AD42`); `$0201` bit 7 off
(`82:AD47`); `$0238 = 0`, `$023A = $0100` to upload the undimmed palette
(`82:AD4E-AD57`); `RTL`.

**What the caller does with the result** (`80:8865-88B0`):

| `$7E:560C` | Code | Effect |
|------------|------|--------|
| bit 15 clear | `80:883E` | `CLC`, `RTS`; `80:850D` goes back to the title |
| bits 15 and 14 set | `80:886D-8876` | `A AND $00FF`, `SEC`, `RTS`; the top level plays that field (`80:8511`) |
| bit 15 set, 14 clear | `80:8877-88B0` | `$025B` = the low byte, `$0204 = $8100 OR (bit 12 of the result)` (`80:887E-8889`), `80:87F6`, `$0257 = 0`, `$0259 = $1000`, `81:EC81`, music from field byte 5, then the play loop `80:86FC` |

`$0204` bit 8 is what makes the field take its input from the demo
pointer ("Pad input" below). When the replay ends, `80:88B0` branches to
`80:8856`, which sets `$0204 = $8000` and calls `82:AB1E` again — a replay
always comes back to this menu, and to the other HDMA table.

The middle row is not reachable from this menu as the code stands: the
only writers of `$7E:560C` are `82:AB3E` (0), `82:BAE7`
(`$8000 OR ($84 AND $1FFF)`, bit 14 clear) and `82:B64F`/`82:B66B`, which
belong to the `82:AB17` menu. Open, with the rest of this screen: what
the five labels say; bits 14 and 15 of `$7E:5608`; the meaning of the
entry word at +$0C beyond its low 13 bits becoming the field and bit 12
becoming `$0204` bit 0; and the record formats `82:C5FE` writes and
`82:C6DB` removes.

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
