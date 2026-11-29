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
   `80:845C` (`8A 43 95 A0 90 EC 94 77`), last byte first; a mismatch
   (`80:802F` → `80:8036`) and a match (`80:8034` → `80:803C`) both call
   `82:C3BD` and reach `80:8040`, and the test changes nothing that follows
   (below).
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

**The signature test has no effect.** The two sides leave different
registers, flags and one stack byte, and nothing reads any of them:

- A mismatch leaves X = the index of the first differing byte (counting
  down from 7), A's low byte = that signature byte and N/Z/C from the `CMP`;
  a match leaves X = `$FFFF` (the `DEX` past 0) and A's low byte = `$8A`
  (byte 0). The `JSL`s push different return addresses, so `$1FFD` is left
  `$39` or `$3F` (`$1FFE/$1FFF` = `$80 $80` on both).
- `82:C3BD` begins with `REP #$30` and loads only constants
  (`82:C3BD-C3D5`): it reads no register and no flag, and returns A = 0.
- `80:8040` repeats `REP #$30` and loads X and A with 0
  (`80:8040-8045`); no instruction reads a flag before `CPX` (`80:804E`)
  sets them, and neither side touches Y.
- `$1FFD` is inside `$1A02-$7FFF`, which `80:8053-805F` clears before
  anything reads it.
- Nothing else enters `80:8034-803F`: the listing's only references to
  `80:8036`, `80:803C` and `80:8040` are the step's own `BNE` and `BRA`s,
  and a byte search of the code banks (`$80-$82`, `$9D`) finds no `JMP`,
  `JML`, `JSR` or `JSL` to them.
- The signature cells `$0208-$020F` are read only by `80:802C` and written
  only by `80:8077` (and cleared by `80:8048`).

So reset is the same whether or not the signature was in WRAM. The clear in
step 3 stops at `$7E:7FFF` (`80:805C`) and does not reach the recording
ring `$7E:AFFC-B7FF`; the `82:C3BD` on both sides is what empties it at
every reset. **Verified** (`mesen/reset_probe.lua`):
Mesen's power-on WRAM took `80:8036` with X = 7; a soft reset at frame 120
took `80:803C` with X = `$FFFF`; at `80:806F` both boots had A = X = 0,
P = `$07`, S = `$1FFF`, DB = `$80`, `$1FFD-$1FFF` = 0 and `$7E:AFFC-B003`
= `0000 0000 FFFF FFFF`.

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
| OAM address | `80:83C7-83CD` | `$2102/3 ← $0236 \| $8000` |
| HDMA | `80:83D2-83D5` | `$420C ← $021C` |
| Exit | `80:83D8-83EB` | `$4200=$A1` (NMI, V-IRQ, auto-joypad), `$2100=$0F` |

The table rows are read from the code. Who sets `$0201` and the request
cells `$0226-$022C`, `$0238/$023A`, and why, is below; the remaining
buffers are covered in docs/wram.md and docs/video-design.md.

### Who sets `$0201`

Writers found by searching a listing traced from every
`tools/um_entries*.txt` file and, for code no listing reaches, by scanning
every ROM byte for an absolute or long write opcode (`STA`, `STZ`, `STX`,
`STY`, `TSB`, `TRB`, `INC`/`DEC`, shifts; `abs`, `abs,X/Y`, long) whose
operand is the cell or, for 16-bit stores, the byte below it. Long calls
reach only banks `$80-$82` and `$9D`; there the only hit outside the
listing is `82:D7E2`, inside the credits' strings (`82:D59A-D995`,
Ending). The same
search covers `$0226-$022D` and `$0238-$023B` below. No indexed store has a base in
`$0100-$02FF` other than `80:8077` (`$0208`), no `MVN` targets page 2, and
D ≠ 0 only in `80:BD28-BD69` (docs/wram.md). Only bits 7, 6 and 4 are ever
set.

**Bit 7: the NMI uploads** (`80:81C1-81C4`). Each frame loop sets it just
before its yield and clears it just after, so the NMI that ends the yield
uploads a finished frame's buffers, and an NMI that arrives while the next
frame is still being built (a frame that overran) uploads nothing:

| Loop | Set | Cleared |
|------|-----|---------|
| field `80:877B-87DB` | `80:877F` | `80:878A` |
| pause `80:EB47` | `80:EB4B` | `80:EB56` |
| title `80:EC1A` | `80:EC1E` | `80:EC29` |
| ending `80:8635` | `80:8639` | `80:8644` |
| pre-play `82:CAA4` | `82:CCA0` | `82:CCB0` |
| field banner `82:C8FB` | `82:C8FF` | `82:C90A` |

It is left set by `80:8A15` (`80:8A11`, display on), `80:87E1` (field
loop exit), `82:C959` / `82:C97C` (banner end, just before the field
loop), `82:AB32` (replay-menu set-up; the menu's frame step `82:AD8F`
yields with it set throughout) and `82:DC41`, `82:DC9F` (game over). It is
cleared by `80:8A30` (`80:8A2B`, forced blank) and `82:AD49` (replay-menu
teardown), and with the whole byte by `80:80D1` (reset), `80:86E1` (ending
end) and `82:DA6C` (boot screen). The boot screen never sets it, so its
NMIs neither upload nor write `$2100`, and its own fade (`82:DA94-DA96`)
stands.

**Bit 6: re-arm without uploads** (`80:819D-81A1` → `80:83D8-83E1`:
`$4200 = $A1`, `$2100 = $0F`). Set by `80:8778` (field loop start),
`80:8632` (ending start) and `80:86D9` (ending end, already set); cleared
by `80:87E6` (field loop exit), `82:DC46` and `82:DCA4` (game over) and the
three whole-byte clears. It is therefore on through the field loop (with
its pause) and the whole ending, where the water routine `80:E65C` arms
the IRQ (the field banner, `82:C90D`, also runs the water routine, with
bit 6 still clear). The IRQ turns `$2100` down at the water line and
disables itself (IRQ below); on a frame whose NMI skips the uploads, bit 6
still restores full brightness for the top of the next frame and
re-enables the V-IRQ, so the water line survives a frame that overran. With bits 7 and 6 both clear the NMI only counts
(`80:81BE`): the boot screen, and the stretches after `80:8A2B` where the
screen stays blanked.

**Bit 4: HUD digits** (`80:8340-837B`, uploads `$0300-$031F` to BG3 map
words `$05F6`, `$05A7`, `$05B8`, only on the bit-7 path). Set by every
scene init (`80:87FD`); cleared by the title (`80:EBD1`) and the game over
(`82:DC5B`) right after their scene init, by the ending when its water
phase ends (`80:869C`), and by the three whole-byte clears. So it is on
from a field's scene init through its play, pause and pause menus.

### Who sets `$0226-$022C`

The NMI uploads a block when bit 15 of its cell is clear and then sets that
bit (`80:81EC-81F4`, `80:824A-8252`, `80:8280-8288`, `80:82B6-82BE`). Every
requester forms a word with bit 15 set for the frame it wants (from a
table, or with `$8000` added), compares it with the cell, and only when
they differ stores it AND `$7FFF`; after the upload the cell equals that
word again, so a block is sent once per change of frame.

| Cell | Writer | Value | Why |
|------|--------|-------|-----|
| `$0226` | `80:A616-A624` (player sprite `80:A4E1`) | word `80:9FD9[$0420]` | the player's body frame, 4×`$60` bytes from `$8F:(v OR $8000)`; the two `$FFFF` entries (`80:A067`, `80:A069`: frames `$8E`, `$90`) give `$7FFF`, the `$7E:6000` buffer. The exit-door sequence ends on frame `$8E` after clearing `$7E:6000-617F` (`80:A8C8-A8E4`), so the player vanishes |
| `$0226` | `80:AC67` (`STZ`, death sequence) | 0 | `80:ACAE` (`80:AC5E`) has just redrawn the frame in `$7E:6000` from bank `$8F` and `$0420 = $90` (`80:AC61-AC64`); clearing the cell makes the next compare differ, so the builder requests `$7FFF` again and the changed buffer is re-sent |
| `$0228` | `80:A606-A613` (player sprite) | word `80:A073[$0432]`, only when negative | the rod, 2×`$40` bytes from `$99` |
| `$0228` | `80:A457-A46B` (player sprite while `$043C` is negative, `80:A4EA-A4ED` → `80:A4D3`) | word `80:A451[$0420 AND $FE]` | death frames |
| `$022A` | `80:B83E-B852` (line and lure sprites `80:B604`, which writes OAM entry 0 at `80:B828-B82E`) | `$8100 + (b << 7)`, b = low byte of the word at `80:B56D+X` (0-6 in that table) | 2×`$40` bytes from `$9B` |
| `$022C` | `80:B855-B869` (same routine) | `(($8E AND 7) << 5) OR $8000` | `$20` bytes from `$9B` to VRAM `$0100`, the tile OAM entry 0 uses (`$1BE2 = $2010`, `80:B82B`); 8 frames |
| all four | `80:882E-8837` (scene init `80:87F6`) | `$FFFF` | nothing pending |
| all four | `82:AD36-AD42` (replay-menu teardown) | `TRB #$8000` | sends the last blocks again, because the teardown cleared VRAM words `$0000-$03FF` (`82:AC97-ACCF`), which hold the `$0226` and `$022C` targets; a cell still `$FFFF` (nothing loaded since the scene init) becomes `$7FFF`, which for `$0226` means a `$7E:6000` upload |
| all four | `80:81F4`, `80:8252`, `80:8288`, `80:82BE` (NMI) | OR `$8000` | done |

### Who sets `$0238/$023A`

The NMI sends `2 × $023A` bytes from `$7E:5200 + 2 × $0238` to CGRAM
colour `$0238` when `$0238` is not negative, then sets its bit 15
(`80:837E-83AB`). `$023A` is only written beside `$0238`.

| Writer | `$0238`, `$023A` | Why |
|--------|------------------|-----|
| `80:883A` (scene init) | `$FFFF`, — | nothing pending |
| `82:862E-8637`, `82:865D-8666` (object handler `82:85EE`) | `$71`, 6 | conveyor colour cycling, one per direction (docs/gfx.md "Palette cycling") |
| `82:AB8D-AB99` (replay-menu set-up) | 0, `$100` | the dimmed palette (Replay menu above) |
| `82:AD4E-AD57` (replay-menu teardown) | 0, `$100` | the original palette |
| `82:CF98-CFA6` (ending, from `82:CF8C` and `82:D076`) | block × `$20`, `$20` | palette fade (Ending below) |
| `82:D01D-D026` (ending, `82:CFE0`) | `$F0`, `$10` | 16 colours from `82:D4AA` |
| `80:83AB` (NMI) | bit 15 set | done |

**Verified** (`mesen/writers_probe.lua`, output
`ref/re-disasm/writers.txt`: 13188 frames from power-on through the boot
screen, title, a new game with a pause, a time-over death and retry, a
forced exit into the ending, the game over, the replay menu and the attract
demo): every write to `$0201`, `$0226-$022D` and `$0238-$023B` came from
the instructions above or from reset's clear (`80:8040-806D`). Not
reached in that run: `80:AC67` and the `82:862E-8637` direction.

## IRQ (80:8433)

`$4211` acknowledged; `$4200 = $81` (V-IRQ off again, `80:8436-843C`);
`$213F` read, then in a loop `$2137` latches the counters and `$213C` is
read twice — the H counter's low byte, then its bit 8 in bit 0 — until
`LSR` finds bit 8 set, i.e. H ≥ 256 (`80:8440-8451`); then `$2100 ←
$0BC0` (`80:8453-8456`) and `RTI`. (The write therefore lands at the end of
the line, not at its start.)

**Purpose: the water line.** The IRQ is armed only by the NMI, which sets
`$4200 = $A1` (NMI, V-IRQ, auto-joypad) on its upload path and on the
`$0201` bit-6 path (`80:83D8-83DC`); every other write of `$4200` leaves
V-IRQ off (`80:800E`, `80:80D9`, the register table `80:84D6`, `80:8818`,
`80:8A35`, `82:DA74`, and the IRQ's own). Its line `$4209` is `$0106` from
reset (`80:801C-801F`), the boot screen (`82:DA64-DA67`) and every scene
init (`80:880B-880E`), and is set to anything else only by the water routine
`80:E65C` (`80:E66A-E681`), which runs every field frame (`80:878D`),
every pause frame (`80:EB59`), every banner frame (`82:C90D`) and the
ending's first 240 frames (`80:864E`). It toggles `$0202` bit 0 and sets `$0BC0 = $0A` when the bit
becomes 1 (`80:E64C-E658`), or, when it becomes 0, `$0BC0 = 8` and `$4209`
= `$0BB2 − $0212` — the water line on screen — or `$0106` if that is `$DF`
or more as an unsigned word (`80:E66A-E681`). `$4209` is not rewritten on
the other frames, so the IRQ fires at the same line on both. Below the
water line the brightness therefore alternates between 8 and 10 every
frame; docs/gfx.md "Water" and docs/video-design.md §6 give the whole
effect (with the BG3 wave row), and video-design §6 **verified** the
writes on the V-IRQ line at H = 288, and no IRQ while the line is `$0106`.
The other writers of `$0BC0` are `80:8A22` (`80:8A11`) and `82:AC3B`
(replay-menu set-up), both `$0F`, so an IRQ still armed at the water line
— in a menu opened from the pause (`80:EB93`, `80:EBAA`) — writes full
brightness.

**The ending keeps the last line.** Once the ending's `$0272` reaches 0,
`80:E65C` is no longer called (`80:8649-8656`), so `$0BB2 = $200`
(`80:86A8`) never reaches `$4209`: the line from the last call stays, the
NMI keeps re-arming the IRQ (`$0201` bit 6 stays set until `80:86E1`), and
the credits are drawn with the last `$0BC0` (8 or `$0A`) below that line.
**Verified** (`mesen/ending_probe.lua`, `ref/re-disasm/ending.txt`):
after `82:CFE0` the IRQ wrote `$08` at scanline 208 in 499 of every 500
frames for 2500 credits frames, and `ref/re-disasm/shots/re-disasm/
end_f04253.png` shows the bottom rows darker.

## Register setup (80:84B4)

Two lists of (register offset, value) pairs, ended by a negative offset:
PPU `$2100+` from `80:8464`, CPU I/O `$4200+` from `80:84AB`.

- PPU: `$2100=$8F` (forced blank), `$2101=$00`, `$2105=$29`, `$2106=$00`,
  `$2107=$41`, `$2108=$3C`, `$2109=$04`, `$210B=$40`, `$210C=$00`,
  `$210D-$2114` (scroll) written `00,00` / `FF,FF` pairs, `$2123-$2125=0`,
  `$212C-$2131=0`, `$2133=0`.
- CPU: `$4200=0`, `$420B=0`, `$420C=0`, `$420D=$01` (FastROM).

`$2105=$29`: BG mode 1 with the BG3 priority bit (bit 3) and 16x16
characters on BG2 (bit 5; fullsnes "SNES PPU BG Control", `docs/gfx.md`
"BG2 picture"). This is only the starting state; each scene's own `$2105`
writes are what matter.

## Sound interface (9D:8000)

- `JSL 9D:8000` → `9D:8008`: clears `$1840-$19FF` (`STZ $183F,X` for X =
  `$01C0..1`), waits for `$2140/$2141 = $BBAA`, then uploads blocks listed
  from `9D:8808` (IPL protocol).
- `JSL 9D:8004` → `9D:80DA`: the command entry. DB=`$1D` (`9D:80E6`
  `LDA #$1D; PHA; PLB`; every call is encoded `JSL $1D:8004`, e.g.
  `80:8161`), D=`$1900`; command in `$1900` (0 = none), parameter in
  `$1902`; command 1 → `9D:814E`. The dispatcher: `docs/audio.md`.

## Decompressor (80:8F34)

Input: `$80-$82` source pointer (the bank `$82` becomes the data bank and Y
walks the source, `80:8F39-8F3D`), X = destination offset in bank `$7E`
(`80:8F41`). Work cells: `$88` flag byte and `$89` flags left
(`80:8F57-8F5F`), `$8A` copy count, `$8C` control byte, `$C0-$CF` the
16-byte history ring, cleared at the start (`80:8F45-8F53`), with `$92` its
next slot (`80:8F43`), `$90` output position, `$86` bytes until the
callback.

- `80:8F57-8F5F`: a flag byte. For each of its 8 flags the next source byte
  c is read first (`80:8F61-8F64`), then the flag is shifted out of `$88`,
  MSB first (`80:8F65-8F6C`).
- Flag clear, literal (`80:8F6E-8F82`): c → `$7E:[$90]`, `$90` + 1, c →
  `$C0+[$92]`, `$92` = (`$92` + 1) AND `$0F`.
- Flag set, back-reference (`80:8F9E-9013`): c → `$8C`.
  - n = c >> 4 (`80:8FA0-8FA6`); n ≠ 0 → count = n + 1, 2-16.
  - n = 0: the next byte b (`80:8FAB-8FAF`; a 16-bit read masked to its low
    byte, one `INY`); b ≠ 0 → count = b + 1, 2-256.
  - b = 0: the next two bytes as a word w, low byte first (`80:8FB4-8FC1`).
    w = 0 is the end of the stream (`80:8FC2-8FC5` → `80:901E`: `PLB`,
    `RTL`). Otherwise count = w + 1 in 16 bits (`80:8FC7-8FC8`); w = `$FFFF`
    leaves `$8A` = 0, which the `DEC $8A` / `BNE` loop (`80:900D-9011`) runs
    65536 times, so 2-65536.
  - Start slot Y = ((c AND `$0F`) OR `$FFF0`) + `$92`, AND `$0F`
    (`80:8FCA-8FD9`), i.e. (`$92` + o) mod 16 with o = c AND `$0F`. The
    source pointer is kept on the stack meanwhile (`80:8FCC`, `80:9013`).
  - Copy loop (`80:8FDC-9011`): the byte at `$00C0+Y` (absolute, so read
    through the data bank: every stream the loader uses lies in banks
    `$85-$9B`, `tools/um_comp.py --streams`, where `$0000-$1FFF` is low
    WRAM) goes to `$7E:[$90]` and to the ring at `$92`; `$92` and Y each
    step mod 16 (`80:8FE8-8FFA`).
  - The whole back-reference uses one flag (`80:9014`).

  `$92` is the slot written next, so slot `$92` + o holds the byte output
  16 − o bytes ago: c's low nibble encodes the distance as 16 − distance (o
  = 0 → 16), its high nibble the length − 1, and because the copy writes
  the ring as it reads it the reference may overlap its own output (runs).
  The ring starts at zeros, so references before 16 bytes of output read
  zeros. A back-reference costs 1, 2 or 4 bytes (lengths 2-16, 2-256,
  2-65536).
- After every output byte `$86` is decremented (`80:8F84`, `80:8FFB`); at 0
  the routine pushes Y, DB and a return address and jumps through the
  24-bit pointer at `$83` (`80:8F88-8F8F`, `80:8FFF-9006`); the callback's
  `RTL` lands on `80:8F92` / `80:9009`, which restore DB and Y.

docs/gfx.md "Decompressor" gives the same format and `tools/um_comp.py`
implements it (**verified** there against all 61 streams the loader uses).
Callers: `80:AFB0`, `80:B000`, `80:B019` — also the only ones in a listing
traced from every `tools/um_entries*.txt` file.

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

Task 0 starts here (Kernel) and never returns. The top level is one loop
around the title; every screen is a routine with its own frame loop (one
`JSL 80:8178` yield per frame) that returns to it. **Verified** state
entries, S and the stack bytes below are from `mesen/writers_probe.lua`
and `mesen/rtl_probe.lua` (run through `tools/mesen_run.py`; outputs
`ref/re-disasm/writers.txt`, `rtl.txt`).

**Entry** (`80:84DF-84FB`, once):

1. 16-bit stores `$0255 = 0`, then `$0254 = $6158` (`80:84E1-84EA`): the
   high score `$0254-$0256` (three BCD bytes, low first; raised to the
   score by `80:E84A-E864`, drawn by `80:E872-E878`) starts at 6158.
2. Register setup `80:84B4` (`80:84ED`), the boot screen `JSL 82:D9BD`
   (`80:84F0`, below), register setup again (`80:84F4`), which undoes the
   boot screen's own register table `82:D996` (docs/gfx.md "Register writes
   per scene").
3. `$025B = 0` (`80:84F9`), then the title loop `80:84FC`.

**States.**

| State | Routine | Entered from | Leaves to |
|-------|---------|--------------|-----------|
| Boot screen | `82:D9BD` | entry | title |
| Title | `80:EBC6` | `80:84FC`, after every other state | dispatch `80:8501` |
| Attract demo | `80:88B2`: `82:AA9A` picks a demo, then one field (Attract demo selection) | dispatch, result `$FFFF` | title (`80:8519`) |
| Replay menu | `80:8840` → `82:AB1E` (Replay menu) | dispatch, result 1 | title (carry clear, `80:850D`), or new game at field `$025B` = result low byte (carry set, `80:850F-8514`) |
| New game | `80:8522-8557` | dispatch, result low byte 0; replay menu | play pass |
| Play pass | `80:855A-85B6` | new game; itself after a lost try; exit | exit, play pass again, or game over |
| Exit | `80:85C2-8615` | play pass with `$0202` bit 14 | play pass (`80:8552`), or ending |
| Ending | `80:8618-86F9` | exit to `$FF` | game over (`80:86F9` → `80:85B8`) |
| Game over | `82:DC3A` | `80:85BB` | title (`80:85BF`) |

**Dispatch** (`80:8501-851A`). `BIT #$00FF` sets only Z, so the `BMI` at
`80:8508` tests the N flag the title left, which is from `LDA $0270`
(`80:EC4F`) whenever the low byte is not 0 (Title below):

- low byte 0 — START, result 0, or `$8000` after exactly 100 Select presses
  — → `80:851B`: `$025B = 0`, new game;
- `$FFFF` (timeout) → `80:8516`: attract demo;
- 1 (REPLAY) → `80:850A`: replay menu.

**New game** (`80:8522-8557`): the result is kept on the stack (`80:8524`,
`80:853F`); `80:8A2B` (forced blank); `$0204 = $8000`; a 16-bit `STZ
$0257` and a 16-bit `$0259 = $1000` (`80:8530-8536`) clear the score
`$0257-$0259` (three BCD bytes; `80:E820` adds to it, `80:E867-E86F` draws
it) and set the lives `$025A` to BCD 10; the session time `$0252 = $0708`,
1800 seconds; if the result was negative, `$0252 = $012C` (300) and
`$0204` bit 10 (`80:8540-854B`), the "(5 MIN.)" mode of the title; `JSL
82:C57A` (recorder, below); `$0204` bit 0 cleared (`80:8552-8557`).
**Verified**: at the first pass `$025A = $10`, `$0252 = $0708`.

`$0252` falls by 1 every 60 field frames while `$0202` bit 10 is clear
(`80:E990-E9AD`; bit 10 is set when a death starts, `80:91BE-91C4`, when
the exit door is entered, `80:A80D-A810`, and by the ending,
`80:861A-861D`) and by 20 for every lost try (`80:859A-85A6`); its only
use is the exit rule below.

**Play pass** (`80:855A-85B6`), one try at field `$025B`:

| # | Call | Role |
|---|------|------|
| 1 | `80:87F6` | scene init (below) |
| 2 | `81:EC81` | field variables (docs/fields.md "Loading sequence") |
| 3 | `80:E49A`, `80:E788`, `80:E501`, `80:8A81` | BG3 font, HUD, HDMA, whole CGRAM |
| 4 | `80:9084` (X = 5), `80:8907` | music = record byte 5 (`80:8571-8578`) |
| 5 | `82:CAA4` | pre-play sequence, only for the fields listed at `82:CD95` (`82:CAA8-CABE`); contents in docs/fields.md "Pre-play lesson" |
| 6 | `82:C5BC` | recorder: new field entry; points `$0262` into the ring so that `80:8B49` records the try |
| 7 | `80:86FC` | the field: set-up, the banner `82:C838` (below), then the frame loop `80:877B-87DB` until `$0202` bit 15 (docs/physics.md §1, docs/fields.md) |
| 8 | `80:8BE7` | recorder: closes the try's input record, unless in playback (`$0204` bit 8) or not recording (`$0262` negative) |

Then (`80:858A-85B6`): `$0202` bit 14 set → exit. Bit 14 is set only at
`80:A900`, together with bit 15, when the exit-door counter `$043A`
reaches `$C0` (`80:A8B8-A8C1`). Otherwise the try was lost (the death
sequence ends the field loop with bit 15 alone, `80:AA28-AA2E`; running
out of time starts it, `80:E9F8-E9FB` → `80:914E`): `82:C53D` (recorder),
`$0252 −= 20` with floor 0, `$025A −= 1` in BCD (`80:85AB-85B3`); no
borrow → the same field again from `80:855A`, which skips the bit-0 clear
at `80:8552`; borrow → `$025A = 0` and the game over (`80:85B8-85BF`).

**Exit** (`80:85C2-8615`): `82:C51F` (recorder); the next field is record
byte `$21 + ($043B AND 3)` (`80:85C8-85D9`); `$FF` → ending (`80:85DF`);
otherwise `$025B` = it (`80:85E1`). While session time is left (`$0252` ≠
0, `80:85E4-85E7`) the next pass starts at `80:8552`. With `$0252` = 0: if
`$0204` bit 10 is set (5-minute mode), or the new field's record byte 4
(its number, which the banner draws) is `$0C` or more (`80:85F1-85F9`),
`$025B` follows exit 0 (record byte `$21`) up to 64 times, stopping before
a `$FF` (`80:85FB-8613`): the game jumps to the last field of that chain.

**`80:85F1` reaches an `RTL` through `JSR`.** `80:85F1` is `JSR 80:909D`
(bytes `20 9D 90`), and `80:909D` ends in `RTL` (`80:90AE`, `6B`; its
other caller, `82:C7F4`, uses `JSL`). The `RTL` takes the program bank
from the byte above the `JSR`'s return address. Task 0's S at the top
level is `$1E3F` (where its initial frame ends, `80:808D-80B3`; **verified**
at `80:8503`), so that byte is `$1E40`: cleared by reset
(`80:8040-806D`), below task 1's frame (`$1E79-$1E7F`) and above task 0's
stack, and **verified** 0. Execution continues at `00:85F4` with S one
byte higher, and everything the top level reaches by `JSR` from then on —
the scene init, `80:86FC` with the field loop, and the routines that loop
calls with `JSR` — runs from bank `$00`, the LoROM mirror of bank `$80`,
outside the FastROM banks `$80-$FF` that `$420D = 1` (`80:84AB` table)
speeds up. Each later exit through `80:85F1` raises S by one more byte.
**Verified** (`mesen/rtl_probe.lua`): with `$0252` forced to 0 at an exit, `80:90AE`
was followed by `00:85F4` with K = `$00` and S = `$1E40`, the next field's
loop started with K = `$00`, and play went on. In a normal game the path
is taken at every exit once 30 minutes of field time are used up.

## Recorder calls from the top level

The demo recorder's ring is `$7E:B000` (Recording ring, after Pad input).
The top level calls:

- `82:C57A` at a new game (`80:854E`): an empty try whose field word is
  `$8000`, the new-game mark;
- `82:C5BC` at every pass (`80:8580`): `82:C43E` writes the field word
  `$2000 OR (($0204 AND 1) << 12) OR $025B` into the ring
  (`82:C460-C486`), and `$0262` is pointed into the ring (`82:C5C2-C5EF`);
- `82:C53D` after a lost try (`80:8594`): clears bit 13 of that word
  (`82:C53D-C552`);
- `82:C51F` at an exit (`80:85C2`): clears bit 13 and sets bit 14
  (`82:C51F-C537`);

both of the last two then close the record, or reset the ring
(`82:C3BD`) when `$0262` is negative (`82:C556-C579`). A saved entry's
word `+$0C` is this ring word, copied there by `82:C5FE` (Recording ring,
"Copy into save RAM"), and is read with the same layout — low 13 bits the
field, bit 12 → `$0204` bit 0 (`80:887E-8889`, `80:88BD-88C8`). `$0204` bit
0 is set only by `81:9D3F`, in `81:9D1C-9D42` (with `$0202` bit 8 clear):
the word `+$10` of the actor's definition (`$1A,Y`, Y = `$90`) is added to
the score (`80:E820`) when it is not negative; when it is negative
`80:E8F4` gives a life (`$025A` + 1 in BCD, at most 99, lives redrawn,
effect `$19`) and bit 0 is set; then the actor's `$A0` is cleared
(`81:9D42`). Nothing but `82:C473` reads bit 0. The ring's whole format
is under Recording ring.

## Scene init (80:87F6) and display helpers

`80:87F6` runs at the start of every screen (`80:855C`, `80:86FE`,
`80:888E`, `80:88CD`, `80:EBCA`; `82:DC50` through `80:8A04`):
`80:8A2B`; `$0201` bit 4 on; `80:8A99` (VRAM queue emptied: `$02F2 =
$0280`, end mark); `80:8A42` (OAM shadow: Y = `$E0` in all 128 entries,
high table 0); `80:8A63` (shadow → OAM, `$220` bytes); `$4209 = $0106` and,
after reading `$4210`, `$4200 = $81` (`80:8809-8818`); `$021C = 0`, `$210C
= 0`; one yield (screen blanked, no uploads); `81:EC72` (16 colours
`81:EC32` → `$7E:5220`); `$0226 = $0228 = $022A = $022C = $0238 = $FFFF`
(`80:8829-883A`), nothing pending.

- `80:8A2B` (`80:8A27` yields first): `SEI`, `$0201` bit 7 off, `$4200 =
  $81`, `$2100 = $8F` (forced blank), `$420C = 0`, `CLI`.
- `80:8A11`: `$0201` bit 7 on, one yield (the NMI uploads what was
  queued), then `$2100 = $0F` and `$0BC0 = $0F` under `SEI`.
- `80:8A04`: the trampoline other banks use to call these (Replay menu).

## Boot screen (82:D9BD)

1. Register table `82:D996` (`82:D9C1-D9D3`, the same pair format as
   `80:84B4`).
2. VRAM (`82:D9D5-DA24`): words `$0000-$000F` cleared; `$0CC0` bytes from
   `97:E660` at word `$2000`; `$400` words cleared at `$4000`; `$180`
   bytes from `82:DABA` at `$4000`.
3. 16 colours from `97:E640` into the CGRAM shadow, each inverted
   (`EOR #$7FFF`, `82:DA26-DA44`).
4. Through `80:8A04` (`82:DA46-DA5E`): `80:8A99`, `80:8A42`, `80:8A63`,
   `80:8A81`.
5. `$4209 = $0106`, `$0201 = 0`, `$4200 = $81`, `$021C = 0`, `$210C = 0`
   (`82:DA62-DA7A`); a yield; `$2100 = $0F` (`82:DA7D-DA85`).
6. 240 frames (`Y = $F0`, `82:DA8A-DAB0`): while Y < 16, `$2100 = Y` — a
   fade from 15 to 1 over the last 15 frames; yield; `80:8BC0` (new
   presses); a new press of B, Start or A (`$9080`) ends it early.
7. `80:8A27` (yield, forced blank), `RTL` (`82:DAB2-DAB9`).

With `$0201 = 0` the NMI does nothing else, so the boot screen's `$2100`
writes stand (Who sets `$0201`).

## Title (80:EBC6)

Setup: `80:87F6`, `$0201` bit 4 off, `80:E49A`, `80:E501`, VRAM queue
flush, `$021C=$20`, `81:EC72`, `80:EC60` (BG setup: 32 colours from
`80:EF01` into the CGRAM shadow `$5200`, BG scroll registers zeroed, VRAM
fill; the menu text through `80:ED8B` from the list at `80:EE55`, and the
sound label `80:EDA9`), `80:8A81`, `80:8A11`, `$212C=$07`,
`$0202=$0204=$0250=$0270=$0274=0`, `$0272 = 1500`, `80:EDBA`, music 5.

**Text.** The menu is BG3 text whose tile numbers are ASCII: the font
`9B:C223` goes to VRAM word `$0010` (`80:ED64-ED7A`, tile 2 onward), so
code c is the glyph at `9B:C223 + 16·(c − 2)`. Rows (word: BG3 map
address, then entries, 0 ends): `80:EE7F` `$060C` cursor (`$6A`), START;
`80:EE93` `$064E` REPLAY; the sound row at `$068D`, `80:EEAD`
"( STEREO )" or `80:EEC7` "(MONAURAL)" by `$1A00` bit 14 (`80:EDA9-EDB9`).
The cursor rows are the words at `80:EEA7`: `$060C`, `$064C`, `$068C`.

**Loop** `80:EC1A-EC45`: `$0201` bit 7 on for one yield, off again; `INC
$0250`; `80:8BC0` (new presses); `80:EF41` (menu); `81:D361` (one random
draw). If `$0202` bit 15 is set the title ends; otherwise `DEC $0272`, and
at 0 `$0270 = $FFFF` and the title ends.

**Menu** `80:EF41-F022`, on `$0244` (new presses):

- Select (`$2000`): `$0274 + 1` (`80:EF49-EF57`). At 100 the 16 bytes at
  `80:EEF1` go to BG3 map `$060C + 8` (`80:EF5A-EF7A`): `6E 65 00 4D 49 4E
  5B 6F`, which in that font read "(5 MIN.)" (glyphs `$65`, `$5B`, `$6E`,
  `$6F` from the font data); at 101 blanks (`80:EEE1`) replace them.
- Up (`$0800`): cursor − 1, below 0 → 2 (`80:EF84-EF8F`); Down or Select
  (`$2400`): cursor + 1, 3 → 0 (`80:EF91-EF9C`). `$0270` = the cursor
  (`80:EF9F`).
- Start or A (`$1080`): cursor 0 or 1 → effect `$19` and `$0202` bit 15,
  which ends the title (`80:EFA2-EFB9`); cursor 2 → `$1A00` bit 14
  toggled, `80:EDBA` (sound command 4, parameter 9 stereo / 10 mono,
  docs/audio.md), effect `$18`, the sound row redrawn (`80:EFBB-EFE3`).
- Cursor moved: a blank (`80:F032`) at the old row's word `80:EEA7[old]`,
  the cursor glyph `$6A` (`80:F034`) at the new one, effect `$18`
  (`80:EFE6-F01F`).
- Any move or sound toggle sets `$0272` to at least 300 (`80:F023-F031`).

**Result** (`80:EC4D-EC5F`): `$0270` when it is not 0 (1 = REPLAY,
`$FFFF` = timeout); otherwise `$8000` if `$0274` is exactly 100, else 0.
So the "(5 MIN.)" game starts when START is taken with the Select count at
100 (Dispatch above).

## Field banner (82:C838)

Called once per field from the set-up, `80:875F`, before the frame loop.

- The label is drawn (`82:C83A` → `82:C7E3`, below).
- Target camera (`82:C83D-C88E`): `82:C768` takes the player position
  (`$0404 − $2000` clamped to `0..$4000`, `$0406 − $5C00` clamped to
  `0..$4800`, both AND `$FFC0`); the distances to `$0214`/`$0216` go to
  `$0270`/`$0272`, the steps (±`$40`, 0 when there) to `$0274`/`$0276`,
  half the larger distance to `$0278` — a line-drawing walk that
  `82:C9BF-C9D3` advances six one-pixel steps per call, and that calls the
  normal camera `80:B25B` instead once both steps are 0 (`82:C9B7`).
- Pads cleared, then one update of the gimmicks, player, actors, line and
  sprites (`82:C891-C8E9`).
- Unless a demo is running (`$0204` bit 9, `82:C8EC-C8F2`): `80:8A11`,
  then up to 128 frames (`82:C8FB-C946`), each with `$0201` bit 7 around
  the yield, the water routine, `80:8BC0` and one camera call `82:C98B`;
  every 16 frames the label is drawn or erased (`82:C920-C935`); a new
  press of B, Start or A ends it early.
- The label (`82:C7E3`): BG3 map `$05CD` gets the HUD glyphs `$8D $9D $8B
  $8E $8F` (`82:C7A1`), then record byte 4 in decimal, tens only when not
  0, digits `$90 + d` (`82:C7F4-C837`). `80:E49A` loads the HUD tiles from
  the ASCII codes in `80:E4DD` (tile `$88 + i` = font glyph `80:E4DD[i]`,
  `80:E4B1-E4D2`): `$88-$8F` are P A U E ! F L D, `$90-$99` the digits,
  `$9C-$9F` H I S C, so the label reads FIELD and the number. (`80:E7B7-
  E7D4` puts HI and SC beside the high score and score.)
- End: label erased (`82:C948`); if the camera has arrived, `$0201` bit 7
  on and return (`82:C94D-C95C`); otherwise the rest of the walk runs with
  the screen blanked (`80:8A27`, then `82:C98B` with the VRAM queue sent
  directly by `80:83EC` each step, `82:C95D-C976`) and the display comes
  back through `80:8A11` (`82:C978-C98A`).

`$0270-$0278` here are scratch; the title and the replay menu use the
same cells for their own purposes.

## Pause (80:EA95)

Called every field frame (`80:8795`). Start (`$0240` bit 12) during a demo
(`$0204` bit 9) sets `$0202` bit 15 and ends the demo (`80:EA99-EAAF`).
Otherwise the pause is allowed only while `$0224` = `$0C` (`80:EAB0-EAB6`:
the field set-up's value, `80:B5ED-B5F2`; the exit door changes it to 9,
`80:A845-A848`) and starts on a new Start press: `$0260` bit 12 holds
"Start was up last frame" (`80:EAB8-EAC3`, `80:EB40-EB43`).

- Start (`80:EAC6-EAED`): `$0260` bits 13 and 7 cleared, `$0202` bit 9
  set, effect `$18`, the label `80:EA7B` (BG3 map `$05CD`, glyphs `$88 $89
  $8A $9E $8B $8C` from `80:EA63`: PAUSE!), sound command 4 with parameter
  4 (music to half volume, docs/audio.md).
- Frames (`80:EB47`): `$0201` bit 7 around the yield; the water routine,
  camera `80:B25B`, OAM start `80:9036`, player sprite `80:A4E1`,
  `81:E72A`, `81:E770`, `82:8132`, line sprites `80:B604`, `80:9048`
  (`80:EB59-EB74`). Then a new Select press (`$0260` bit 13 holds "Select
  was up") gives effect `$19` and opens a replay menu: during playback
  (`$0204` bit 8) `82:AB17`, whose negative result ends the demo through
  `$0202` bit 15, otherwise `82:AB25` (`80:EB77-EBC2`).
- The pause waits for Start to be released, then pressed
  (`80:EAF1-EB19`), or for `$0202` bit 15; then effect `$18`, the label
  erased (`80:EA8D`), `$0202` bit 9 cleared, sound command 4 with
  parameter 5 (volume back) (`80:EB1B-EB39`).

`$0202` bit 9 is what the camera reads as its look mode (`80:B269`,
`80:B329`): it is set only at `80:EAD2` and cleared at `80:EB28` (besides
the whole-word clears at `80:875C`, `80:876B`, `80:EBFB` and `82:CC81`),
so the camera looks around only while paused.

## Ending (80:8618)

Reached from an exit whose next field is `$FF`; the field's screen goes
on.

1. `80:8618-8633`: `$0202` bits 11 and 10 set and bit 15 cleared (bit 10
   stops the clock, `80:E9A0-E9A6`; bit 11 has no reader anywhere in the
   ROM, "`$0202` bit 11" below); `$0272 = 240`; `$0201` bit 6 on.
2. Frame loop `80:8635-86D2`: `$0201` bit 7 around the yield; while
   `$0272` ≠ 0 the water routine `80:E65C`, afterwards `$212C = $13`
   (`80:8647-8656`); `INC $0250`; `82:80C5`, `81:CBD0`, `81:9AA0`,
   `81:DA2E`, `80:9036`, `81:E72A`, `81:E770`, `82:8132` (`80:865E-8679`)
   — the field loop's gimmick, actor and sprite calls without the player,
   camera or line; while `$0272` ≠ 0, `80:E990` (clock and HUD digits),
   `82:CF8C` and `DEC $0272` (`80:8684-8692`); at 0, `82:CFE0`, `$0201`
   bit 4 off, `$021C = $20`, `$0BB2 = $200`, `$0BBC = $0BBE = $C000`,
   `$0BBA = $0BC4 = 0` (`80:8694-86BA`); once `$0272` is 0, `82:D02B`
   every frame (`80:86BD`); then `80:9048`, `80:E5D8`, `81:D298`
   (`80:86C1-86C7`); until `$0202` bit 15.
3. `82:CF8C`: while `$0272` is below 40 (`82:CF90-CF96`) one 32-colour
   block of the CGRAM shadow, block `$0272 AND 7`, is darkened by one step
   in each of R, G and B (floor 0) and requested (`82:CF98-CFDF`).
4. `82:CFE0`: `$0270 = $0274 = 0`; the credits' glyph buffer
   `$7E:C000-CBFF`, slot cache `$7E:CC00-CDFF` and slot table
   `$1000-$10BF` cleared (Credits below); 16 colours from `82:D4AA` to
   colours `$F0-$FF` (OBJ palette 7), requested (`82:CFE0-D02A`).
5. `82:D02B`, the credits: bits 15 and 14 of the 96 slot words
   `$1000-$10BF` cleared (`82:D030-D03E`); `$0274 += $80` every frame and
   `$0270` + 1 whenever its high byte changes, i.e. every second frame
   (`82:D040-D053`); at `$0270 = $0D00` sound command 4 with parameter 3
   (`80:89E9`, `82:D05E-D061`; the slowest fade, docs/audio.md); from
   there on each step also runs `82:CF98` (`82:D076`); at `$0D78`, `$0202`
   bit 15 (`82:D06B-D073`) — on the 6896th call, the first being in the
   frame of `82:CFE0`; then the drawing (`82:D07E`, Credits below).
6. End (`80:86D5-86F9`): `$0201` bit 6 on, `80:8A27`, `$0201 = 0`, `CLI`,
   120 yields, `80:88E5` (sound commands 3/1 and 2/0), then `80:85B8`:
   `$025A = 0` and the game over.

The IRQ keeps the last water line through the credits (IRQ above).
**Verified** (`mesen/writers_probe.lua`): the ending entered at frame 2491 reached
the game over at frame 9759.

### Credits (82:D07E-D4A9)

The staff credits are sprites: one OBJ per character, from a glyph cache
of 96 OBJ tiles that is refilled as lines scroll in.

**Lines.** `82:D4CA` holds 4-byte entries, a word dy and a word string
pointer (bank `$82`): 51 lines, then an entry with dy = `$8000`
(`82:D596`). Line i lies at y = (the dy of lines 0 to i, summed) −
`$0270`: line 0, an empty string (`82:D59A`), at 224, the last at 3280
(`$0CD0`), so the text rises half a pixel a frame. `82:D07E-D097`: `$96` = −1, A =
−`$0270`, dy added (and `$96` + 1) until A is not negative — the first
line not above the screen; `82:D099-D0B2`: that line and the following
ones are drawn (`82:D298`, A = y, Y = string, `$96` the line number) while
y < `$EC`. The terminator's `$8000` makes the sum positive in the first
loop or at least `$EC` in the second, so the walk stops on its (empty)
string. The strings fill `82:D59A-D995`; two of them no entry points to
(`82:D7EE-D801`, `82:D976-D983`).

**Strings** (`82:D298-D2C7`, `$84` = x from 0, `$86` = y): a word 0
ends the string; a word with bit 15 moves x by its low 15 bits as a signed
number (`82:D2B6-D2C3`: `AND #$7FFF`, `EOR #$4000`, − `$4000`); any other
word is a character code c (all below `$100`). c bit 7 set: a 16×16
character, glyph 128 bytes at `95:8000 + 128·(c AND $7F)` (codes
`$80-$EC` used); clear: an 8×8 character, glyph 32 bytes at
`9B:8CAA + 32·c` (codes 1-`$64`). x then advances by 14 or 10
(`82:D461-D477`), except after codes 1 and 2, which are drawn 4 px left
and 6 px up (`82:D429-D437`) and do not advance: the voicing marks (their
glyphs are two ticks and a ring in the tile's bottom-left corner), so
they land on the previous character's top right.

**Sprites** (`82:D3FC-D45E`). Each character takes the OAM shadow entry
below `$027E` (`$027E` − 4), unless `$027C` ≥ `$027E`, the OAM
builder's bounds (`80:9036`, `82:D402-D411`). Word 0 =
((y − 12) AND `$FF`) << 8 OR x; word 1 = tile OR `$3E00`: priority 3,
palette 7 (colours `$F0-$FF`, `82:D4AA`), name table 0. The high-table
bits (masks `82:D480`, `82:D488`) clear X bit 8 and set the size bit for
16×16 characters (`82:D43A-D45E`); OBJ sizes are 8×8 and 16×16
(`$2101 = 0`, written only by the register table `80:8464`).

**Glyph cache.** Slot s (0-95) is OBJ tile t (VRAM words `$0000-$05FF`)
through `82:D490`: t = (s AND 1) + 16·((s >> 1) AND 1) + 2·((s >> 2)
AND 7) + 32·(s >> 5), so slots 4k-4k+3 are the 16×16 block t, t+1, t+16,
t+17 with t = 2·(k AND 7) + 32·(k >> 3). The slot table `$1000-$10BF` has
one word per slot: low byte the code (`$FF` in the three other slots of a
16×16 character), bit 15 used this frame, bit 14 loaded this frame. The
cache `$7E:CC00-CDFF` keeps, per line (`$96` AND 7, 64 bytes,
`82:D29E-D2A6`) and character position (`$94` + 2 per character,
`82:D479`), the slot used last time.

- 8×8 (`82:D2EE-D34F`): the cached slot, else any slot 1-95, whose low
  byte is c is reused (`82:D2F5-D309`; `82:D2C8-D2DE` sets bit 15).
  Otherwise the first slot from 1 up with bit 15 clear gets c OR `$C000`,
  and the glyph is copied by `MVN` to `$7E:C000 + 32·t`
  (`82:D30B-D34A`). With none free, `82:D315` branches to itself.
- 16×16 (`82:D377-D3FB`): the same by groups — the cached slot, else
  groups at slot offsets `$B8` down to 8, whose first word holds c are
  reused (`82:D352-D374` marks all four); otherwise the first group from
  `$B8` down whose four words all have bit 15 clear gets c OR `$C000` and
  three `$C0FF`, and 2 × 64 bytes of the glyph go to tiles t, t+1 and
  t+16, t+17 in `$7E:C000` (`82:D39A-D3FA`). Group 0 is never used; with
  no group free, `82:D3A2` branches to itself.

**Upload** (`82:D0B4-D117`): after the lines, the slots are visited in
tile order (`82:D118`, tile → slot offset; `82:D1D8`, 2·t), and every run
of consecutive tiles whose slots have bit 14 is queued as one transfer
through `80:8AA4`: `$7E:C000 + 32·t` to VRAM word `16·t`, 32 bytes a tile
(`82:D0E3-D117`). The NMI sends it with the OAM.

Counted from the table: at most 23 distinct 16×16 codes are on screen at
once (`$0270 = $0BE5`) — every group but 0 — and 34 distinct 8×8 codes
and 56 characters (`$0270 = $0779`).

**Verified** (`mesen/ring_probe.lua`, `ref/re-disasm2/verify2.txt`): the
lines drawn at `$0270` = `$30`, `$100`,
`$500`, `$A00` and `$CC0` had the y and strings computed from `82:D4CA`;
125 runs were queued, each with source − `$C000` = 2 × VRAM word, at most
5 a frame and none dropped by the queue's 16 entries (`80:8AAB`); the
lowest group taken was `$08`, the highest 8×8 slot `$44`; up to 56 credit
sprites a frame, none refused; and the run reached the game over, so
neither branch-to-self was taken. A frame of it shows an 8×8 kana line
over a 16×16 kanji line.

### `$0202` bit 11

Set at `80:861A-861D` and cleared only by the whole-word writes — the
title's `STZ $0202` (`80:EBFB`), where the game over returns, and
`80:875C`, `80:876B` (`TRB #$FFFE`), `82:CC81` — bit 11 is read by
nothing:

- The listing traced from every `tools/um_entries*.txt` file has 40
  instructions with operand `$0202` and none with `$0203`. Its reads test
  bit 0 (`80:E65E-E668`), bit 1 (`82:A38D-A390`), bit 8 (`80:8B36`,
  `81:9D1F`), bit 9 (`80:A53B`, `80:B269`, `80:B329`, `80:C76C`), bit 10
  (`80:E9A0`), bit 14 (`80:858C`) and bit 15 (`80:86CD`, `80:87D8`,
  `80:EAF6`, `80:EB10`, `80:EC3D`); the others are `ORA`/`EOR` + `STA`,
  `TSB` and `TRB`, none followed by a conditional branch. Where A still
  holds the word on a branch or return (`80:A906`, `80:AA31`, `81:9D44`,
  `82:A381`, `80:E9A6` → `80:E9FF`, …) the code reached loads A again
  before any test (`80:B25F`, `81:9AF3`, `82:80E5`, `80:EA01`).
- Every ROM byte was scanned for an absolute,
  absolute-indexed (base `$01FF-$0203`), long or long-indexed (bank
  `$00-$3F`, `$7E` or `$80-$BF`) form of every opcode that reads, tests or
  modifies memory, with operand `$0202` or `$0203`: 338 matches, the 40
  above and 298 in data — banks `$83-$9C` and `$9E`, which no long call
  reaches (Who sets `$0201`), bank `$9D` past its code (`9D:8000-8807`),
  and the tables in the code banks' gaps (`80:9F3F-A374`, `80:B429-B5EC`,
  `80:BD7E-BE72`, `80:D116-D19D`, `80:D37D-D390`, `81:8000-87FF`,
  `81:A283-A298`).
- No indexed read in the listing has a base in `$0100-$02FF` except
  `80:802C` (`CMP $0208,X`, the signature), no immediate `$0202`/`$0203`
  is used as a pointer, and the `MVN`s within bank `$7E`/`$00`
  (`80:AF04`, `80:CBAC`, `81:E3A9`, `82:841B`, `82:84E2`, `82:BD76`)
  only copy.

**Verified** (`mesen/ring_probe.lua`): every read of `$0202-$0203` over 14000
frames (title, a lost try, an exit forced into the ending, the credits,
the game over, the attract demo, a second game) came from the
instructions above; while bit 11 was set (from `80:861D` to the next
title's `80:EBFB`) only `80:86CD`, `80:E65E`, `80:E9A0`, `80:8623`,
`82:D073` and the NMI's 16-bit `LDA $0201` (`80:8340`, which takes
`$0202`'s low byte and tests `$0201` bit 4) read it.

## Game over (82:DC3A)

Called only from `80:85BB`: when the lives borrow, and after the ending
(`80:86F9` → `80:85B8`). **Verified** (`mesen/writers_probe.lua`): entered at frame
9759, back at the title at frame 10333.

1. `$0201` bit 7 on, bit 6 off (`82:DC3D-DC46`); `80:8A27` (`82:DC49`);
   `80:87F6` (`82:DC50`); bit 4 off (`82:DC57-DC5B`); `80:E501`
   (`82:DC5E`); `80:83EC`, the VRAM queue sent at once (`82:DC65`);
   `82:DCD7` builds the screen (below); `$021C = $20`, `$212C/$212D = $06/$10`,
   `$2130/$2131 = $02/$02`, `$2132 = $E0` (`82:DC6F-DC88`, docs/gfx.md);
   `80:8A81`; music 3 (`82:DC94-DC97`); bit 7 on, bit 6 off again
   (`82:DC9B-DCA4`); `80:8A11`.
2. 540 frames (`Y = $021C`, `82:DCB0`): yield, `82:DDAD`, `80:8BC0`; a new
   press of B, Start or A ends it early (`82:DCB3-DCCE`).
3. `$2130 = 0`, `RTL` (`82:DCD0-DCD6`); the top level goes back to the
   title (`80:85BF`).

`$0201` bit 7 stays set through the 540 frames, so every NMI uploads the
OAM shadow and the VRAM queue.

**Builder** (`82:DCD7-DDAC`, under forced blank; `$2115 = $80`, direct
`$2118` writes):

- BG2: `80:E3AB` with `$90-$92` = `89:8000` (`82:DCE0-DCED`), the field's
  picture loader (docs/gfx.md "BG2 picture") with a fixed source instead
  of the theme's (`80:E3DE-E3E0` skips the theme look-up when `$90` ≠ 0):
  `$7000` bytes to VRAM word `$4800`, the 7-row map at `$3F20`, palette 0.
  Its scroll comes from HDMA channel 5 (`80:E568`, set up by `80:E501`
  at `82:DC5E`), the only channel `$021C = $20` enables.
- Colours 0-15 from `80:EF01` (`MVN`, `82:DCF3-DCFC`), over the field
  palette `80:E47A` that `80:E3AB` has just loaded (`80:E3C1-E3CA`).
- `80:9022` (`82:DD01`): Y = `$E0` in all 128 OAM shadow entries.
- VRAM word `$0800`: `$1600` bytes from `92:CB0E` (`82:DD0A-DD1F`), BG3
  2bpp tiles `$100-$25F` (BG3 characters at word 0: `$210C = 0`, scene
  init).
- VRAM word `$1C00`: `$700` bytes from `86:F97E` (`82:DD23-DD38`), OBJ
  tiles `$1C0-$1F7` (`$2101 = 0`).
- OAM shadow from `82:E0DD`, 4 bytes an entry, until an entry whose first
  word is 0 (`82:E1ED`): 68 sprites (`82:DD3A-DD50`); high table all
  `$AA` (`82:DD52-DD60`): 16×16, X bit 8 clear. They are 17 placements
  repeated in four quadrants with attributes `$29`, `$69`, `$A9`, `$E9`
  (palette 4, priority 2, name table 1, each flip), tiles `$1C0-$1CE`,
  `$1E0`, `$1E2`, over x `$40-$BF`, y `$26-$C5`.
- OBJ palette 4 (colours `$C0-$CF`) from `82:E1EF` (`82:DD62-DD71`).
- BG3 map `$0400-$07FF` cleared (`82:DD73-DD80`), then the title's row
  writer `80:ED8B` (word VRAM address, words up to a 0, next address, 0
  ends) with `82:DDED`: tiles `$100-$103` at `$064E` and `$110-$113` at
  `$066E` (map rows 18-19, columns 14-17), palette 4 with the priority
  bit; drawn from `92:CB0E` they are the hiragana おわり ("the end").
- `$0250 = 0`, one `82:DDAD` (`82:DD84-DD8E`); BG3 scroll H 0, V
  `$FFFB` (`82:DD91-DDA0`), so BG3 appears 4 lines below its map
  (docs/video-design.md §1); colour `$11` = `$318C` (`82:DDA5-DDA8`).
  BG3 palette 4 is colours `$10-$13`; `$12` and `$13` are the scene
  init's (`81:EC72`, 16 colours from `81:EC32` to `$7E:5220`).

The main screen holds BG2 and BG3, the sub screen only OBJ, and colour
math adds the sub screen to BG2 (`82:DC78-DC88`): the 68 sprites are
never drawn as such; they brighten the lattice where they lie, the light
in docs/video-design.md §7.

**Frame step** (`82:DDAD-DDEC`), once in the builder and after every
yield: `$0250 += $30`, AND `$FF` once it reaches `$600` (`82:DDB1-DDC0`),
a 32-frame cycle; bits 9-10 of `$0250` (`XBA`, `AND #6`) pick the word
`82:DE07[f]` — `$DE0D`, `$DEFD`, `$DFED` (f = 6 never occurs: the high
byte stays below 6) — and ten
transfers of `$18` bytes from bank `$82` at that word + `$18`·r to BG3
map `$050A + $20`·r are queued through `80:8AA4` (`82:DDC8-DDEA`): a
12×10-tile picture (tiles `$120-$25B`, palette 4) at map columns 10-21,
rows 8-17, above the label, in three frames shown for 11, 11 and 10
frames of each cycle. The ten rows are queued every frame (240 bytes),
whether the frame changed or not.

**Verified** (`mesen/ring_probe.lua`): after the builder 68 OAM entries had Y ≠ `$E0`,
the high table was all `$AA` and `$7E:5222 = $318C`; the step's sources
ran `$DE0D` ×10 (the first cycle starts at `$0250 = $30`), then `$DEFD`
×11, `$DFED` ×10, `$DE0D` ×11 and so on; a frame shows the lit lattice,
the picture and おわり.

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
`$7F7F` at `82:C283-C2A7`), +$0C a word `82:C75E` returns in `$84` (the
field word of the recorded try), +$0E that try's `$00FF` placeholder,
+$10 the first input record (Recording ring, "Copy into save RAM": playback
starts at +$0E with count 1, so +$0E itself is never decoded). `82:C73E`
takes the entry index in A (0 = the newest entry, `82:C742-C746`) and returns
`$80` = offset, `$82` = length, `$84` = that word, carry set if there is
no such entry.

**Main loop** (`82:B5A7`). `82:B53D` draws the frame (`82:AE4F`, size
`$1006` or `$1007` by the sign of `$7E:560A`), its title — ASCII `REPLAY`
at `82:BD90` — and the item list; `82:B113` wipes it in. Then, per pass
(`82:B5AF`): `82:B58A` reloads the cursor state, `$94 = $B566` names the
row-text callback, and `82:B3F8` runs one selection. `82:B3F8` returns
A = (window top << 8) | cursor, stored in `$7E:5600` (`82:B5BA`), and Y =
the cursor, or `$FFFF` when B or Select ended it (`82:B481-B494`).

- Y < 0 **or Y = 0** → `82:B5DA`: `82:AEF6` clears `$7E:5500-55FF`,
  `82:B167` wipes out, `RTS`. Item 0 leaves the menu by exactly the path
  B and Select take.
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
`$DA` (`82:B460-B476`). The loop ends on a new press of `$A080` (B, Select
or A, `82:B47C`); B or Select (`$A000`) cancels, A plays effect `$19`
(`82:B48D`); Start (`$1000`) does nothing here. The message boxes wait the
same way for their own masks, pushed at entry: `82:B303` `$A080`, `82:B30B`
`$A081`, and the erase's `82:B2FB` `$B001`, the one that takes Start
(`82:B2FB-B30F`); the callers test the result's `$A000` for a cancel. The
cursor blinks by writing `$3040` and 0 into the row every 8 frames
(`82:B404-B424`).

**On the Loopy** (DIFFERENCES.md rows 14-16): the text is English
(`tools/um_patches.py`), the menus are opened from the pause with D, and A
or D take while B or C cancel. **The save into save RAM locked up** on the
console until `82:C6AC-C6D7` was given its widths by hand
(`tools/um_widths_static.txt`): the census never ran it, and after the
`PLP` at `82:C6AB` the translator had kept the 8-bit decode of
`82:C6BE` `89 00 20` — `BIT #$00`, then a `JSR $07F0` into work RAM —
where the code runs 16-bit, `BIT #$2000` and `BEQ 82:C6CA`.

**The five entries.** `82:B566` is a routine, not a table: index × 2 picks
a word from `82:B580` (five entries: `$BDDD, $BE19, $BDEC, $BDFB, $BE0A`)
when `$7E:560A` is negative, or from `82:B578` (the same four without
`$BE19`) when it is not. The handler is the word at `$B5E4 + 2·cursor`:

| Cursor | Label | Codes | Text | Handler |
|--------|-------|-------|------|---------|
| 0 | `82:BDDD` | `33 24 3E 39` | もどる, "back" | none — leaves the menu (`82:B5C1`) |
| 1 | `82:BE19` | `1B 12 1E 12 1D 39` | さいせいする, "play" | `82:BA76` — play a saved replay |
| 2 | `82:BDEC` | `1E 10 2C 3E 1D 39` | せーぶする, "save" | `82:BB1D` — copy a recording into save RAM |
| 3 | `82:BDFB` | `25 2F 14 06 16 14 39` | なまえをかえる, "change the name" | `82:BC35` — edit an entry's name |
| 4 | `82:BE0A` | `2C 07 12 39 06 19 1D` | ふぁいるをけす, "erase the file" | `82:BD12` — erase an entry |

The `82:AB25` menu reaches the same three handlers through
`$B5DE + 2·cursor` (`82:B5E0-B5E6`); the item this one adds is cursor 1,
and with it `82:BA76`.

**The labels' text.** The menu's text is the game's own glyph codes, drawn
by `82:B1A2` into the buffer `$7E:5400`: codes below `$60` are the tile
number, `$60` and up get `+$30`, `$80` and up are control codes
(`82:B1AF-B1C4`, `82:B1DF-B26C`); only Roman text is ASCII — `REPLAY`
`82:BD90`, `BUFFER` `82:BD9A`, `SRAM` `82:BDA4`, `FILE NAME` `82:BDAC`. Each
label is `$F0` (attribute `$3000`: BG3 palette 4, colours `$10-$13`, which
the dimming spares, with priority; `82:B202-B217`), the codes above, code
0 (a blank tile) to the row's end, and `$FF`. All the label codes are
below `$60`, so each is drawn as tile c. BG3 characters are at VRAM word 0
(`$210C = 0`, `80:881E`) and the menu loads no font: its set-up writes
only tiles `$60-$7F` (words `$0300-$03FF`, its window map, `82:ABDC-ABF7`),
`$88-$8F`, `$9C-$9F` and `$BC` (`82:ABB0-ABDB`). Tiles 2-`$7F` are the
title's font, `9B:C223 + 16·(c − 2)` sent to word `$0010` (`80:ED64-ED7A`,
Title "Text"); no other code loads them (`80:E4C9` loads 24 HUD tiles at
`$0440`, `80:ECE3` BG1 copies at `$0820`). Rendered from `9B:C223`, codes
`$11-$3D` are the hiragana あ to ん in kana order, `$06` を, `$07` ぁ, `$0E`
ょ, `$10` ー, `$3E` ゛ (written after the kana it voices) and `$05` ・: the
order of the half-width katakana codes `$A5-$DE` (JIS X 0201) less `$A0`,
the code in which the save-RAM signature `82:C308` spells ウミハラ. That
gives the column "Text" above. The same font writes both lists' head line
(`82:BDC3`: あきえりあ・・・, "free area", then the free bytes: the ring's
from `82:B3A5`, save RAM's `$800 − $0270` from `82:B3DB`) and the save-RAM
list's row 1 (below). **Verified**: `ref/re-fields/shots/menu/m00505.png`
(`mesen/menu_probe.lua`) shows the five rows under REPLAY in this order;
opened from the pause (`mesen/pause_menu_probe.lua`, field 0) the
`82:AB25` menu showed もどる, せーぶする, なまえをかえる and ふぁいるをけす,
with VRAM words `$0010-$003F` still holding `9B:C223`'s first glyphs.

- **`82:BA76`, play.** Needs `$0272` ≠ 0, else the message at `82:C060`
  (`82:BA73` → `82:BC1E`). `82:B7D2` draws the SRAM list and `82:B7EC`
  picks an entry (its list has two head rows: row 0 cancels, row 1 toggles
  bit 15 of `$7E:5608` and redraws — what the list shows for each entry,
  below — and rows 2 up are the `$0272` entries, `82:B7FB-B815`).
  `82:C73E` resolves the choice and
  `82:B30B` shows a confirmation (block `82:C108`); B or Select (`$A000`) returns to the
  list. Otherwise the demo pointer is set exactly as the attract selection
  sets it — `$0264 = $70`, `$0262 = (entry offset) + $0E`, `$0265 = 1`
  (`82:BACA-BADC`, compare `82:AAF9-AB16`) — and
  `$7E:560C = ($84 AND $1FFF) OR $8000` (`82:BADF-BAE7`), after which the
  menu clears and returns (`82:BAEB-BAEE`).
- **`82:BB1D`, copy from the ring.** `82:B704` draws the BUFFER box and
  `82:B71E` picks one of the `$0274` ring entries (row 0 cancels,
  `82:B72D`); `82:C5FE` with X = `$FFFF` only checks the room
  (`82:BB43-BB4C`; a try that must be cut is announced with block
  `82:BFEC`, `82:BB4F-BB5B`); the name editor `82:B8E4`/`82:B8F3` then
  fills the eight name bytes at `$7E:5700`, whose cursor is the four
  nibbles of `$7E:5606` (`82:B8BA-B8E3`); after a confirmation
  (`82:BBF5-BC07`) `82:C5FE` appends the try to the save-RAM list
  (`82:BBAA-BC0A`; the entry it writes: Recording ring, "Copy into save
  RAM").
- **`82:BC35`, rename.** Needs `$0272` ≠ 0; the entry's name words
  `$70:+4..+$0A` are copied to `$7E:5700-5706`, with `$82` and `$84` to
  `$7E:5708`/`$570A` (`82:BC50-BC78`), and the same editor runs.
- **`82:BD12`, erase.** Needs `$0272` ≠ 0; picks an entry, confirms
  (`82:B2FB`, block `82:C0BD`, text containing ASCII `START`), then
  `82:C6DB` removes it, `82:C310` recounts and the list is redrawn
  (`82:BD62-BD85`).

Only `82:BA76` writes `$7E:560C`; the other three return with it still 0,
so only "play" ends the menu.

**`$7E:5608`, what the save-RAM list shows.** Its readers and writers are
these (the listing; a byte scan of the ROM finds long `$7E:5608`/`5609`
operands only here and absolute `$5608` only in the data banks `$8C`,
`$92` and `$96`):

- `82:AC7B` clears it at every visit's set-up.
- Bit 14 is set by `82:B7D2` (`82:B7DB-B7E2`), which draws the save-RAM
  list for play, rename and erase (`82:BA84`, `82:BC3F`, `82:BD20`), and
  cleared by `82:B704` (`82:B70D-B714`), which draws the ring's BUFFER list
  for "save" (`82:BB1F`): it says which list was drawn last.
- Bit 15 is toggled by row 1 of the save-RAM list (`82:B801-B808`, then
  the rows are redrawn through `82:B4AA` and the pick starts again at
  `82:B7EC`). Nothing else writes it but the clear, so the choice holds
  for the rest of the visit.
- `82:B75D-B76A` picks row 1's text: bit 15 clear → `82:BE92`, ひょうじ
  ("display", codes `2B 0E 13 1C 3E`) and ASCII `SIZE`; set → `82:BEA2`,
  ひょうじ and `FIELD`.
- `82:B793-B7AA` sets `$E2`, the number drawn after a saved entry's name
  (control code `$81` → `82:B275`, four digits): with bits 15 and 14 both
  set, the field number — byte 4 of the record of field (`$84` AND `$FF`),
  `80:90A2`, the number the banner draws; otherwise `$82`, the entry's
  length from `82:C73E`. `82:B793` serves the list's entry rows
  (`82:B76B-B7B3`), the play and erase confirmations (`82:BAB0`,
  `82:BD4C`) and the FILE NAME screen's head (`82:B817`, from `82:B867`).
  After "save" bit 14 is clear, so that head shows the size `$7E:5708`
  (the BUFFER row's `$E2`, `82:BB91-BB93`) whatever bit 15 says.

So row 1 switches the saved entries between their size and their field
number; the BUFFER list's rows (`82:B6A2`, texts `82:BE46-BE91`) always
show both `FIELD` and the size, and do not use `82:B793`. **Verified**
(`mesen/menu5608_probe.lua`: one save-RAM entry written at power-on,
named `TEST`, length `$12`, field word `$4005`): drawing the list wrote
`$4000` (`82:B7E2`) and showed ひょうじ SIZE and `TEST` 18; taking row 1
wrote `$C000` (`82:B808`) and showed ひょうじ FIELD and 10 (field 5's byte
4); taking it again wrote `$4000`, and SIZE and 18 came back.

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
belong to the `82:AB17` menu.

The entry word at +$0C is the ring's field word (bit 13: the try did not
finish or was cut, bit 14: it ended at an exit; Recording ring), and the
entry `82:C5FE` writes is under Recording ring. `82:C6DB` removes entry i,
counted from the newest as in `82:C73E` (`82:C6DF-C6F3`): it unlinks it
when it is the last (`82:C733-C735`), otherwise moves each later entry
down over it with `MVN $70,$70` and rewrites each moved entry's link to
the next one's new place (`82:C703-C731`); then `82:C2C5` (`82:C739`)
redoes the save-RAM checksum.

## Pad input

**Kernel read** (`80:80FB-8131`, every frame before the tasks run):
`$0240 = ($4218/$4219 & $FFF0)`, then the Y bit (`$4219` bit 6) is ORed in
as A (`$0080`) and the X bit (`$4218` bit 6) as B (`$8000`); `$4016` bit 0
is ORed into bit 0. Pad 2 (`$421A/$421B`, `$4017`) goes to `$0242` the same
way. So in the game's pad word Y acts as A and X acts as B.

**Per-frame source** `80:8B34` (called only from the field loop,
`80:8798`; the title loop `80:EC31` and other screens call just its last
part, `80:8BC0`):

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
`DEC $0265` (`80:8AF5`) and the count's store (`80:8B0C`, the byte AND
`$FF`) run with M = 0, as do the `$0265 = 1` stores (`82:AAEC`,
`82:AB10`, `82:BADC`): `$0265-$0266` is a 16-bit count. For counts 1-255
that is the same as a byte; a count byte of 0 would hold its record for
65536 calls (the `DEC` from 0 gives `$FFFF`), not 256.

**Recording** (`80:8B49-8BBD`): into a ring at `$7E:B000` of 2-byte
records indexed `& $07FE`; the same record's count is incremented while
the buttons are unchanged and the count has not wrapped; `$7E:AFFC` /
`$7E:AFFE` are the ring's pointers; `82:C4A1` is called when the next
record's slot is the oldest try's header. The ring's format and management
are under Recording ring below.

**Built-in demos** (`tools/um_demo.py`): records start 2 bytes after the
table pointer. Demo 0 (`8D:FF51`, 87 records) and demo 2 (`95:FFB2`, 39
records) run to the end of their bank without a `$00FF` word; demo 1
(`9C:9BB8`, 161 records) ends with one at `9C:9CFA`. None of them gets
that far: each ends when its player takes the field's exit door.

The field loop `80:877B-87DB` (one playback call per pass, `80:8798`) is
left only at `80:87D8-87DB`, on `$0202` bit 15; the pause's wait loop
returns to it on the same bit (`80:EAF6-EAF9`, `80:EB10-EB13`). The
listing has 20
absolute writes of `$0202` and none of `$0203` (a byte scan of the ROM for
absolute and long write forms finds the same 20 and one more in bank
`$9D`'s data, `9D:C00F`); five set bit 15 inside the field loop — the
title's `80:EFB6` and the credits' `82:D073` serve other loops, and the
rest set or clear other bits:

| Writer | When | In a built-in attract demo |
|--------|------|----------------------------|
| `80:8B25-8B2B` | playback reads the word `$00FF` | not reached: the records played stop short (below) |
| `80:A8FB-A903` | the exit-door counter `$043A` reaches `$C0` (`80:A8B8-A8C1`), with bit 14 | ends all three |
| `80:AA28-AA2E` | the death sequence ends: a death, or the field timer `$026E` running out (`80:E9F8-E9FB` → `80:914E`) | the timer cannot: record bytes `$1F-$20` give fields `$00`, `$03`, `$27` 5:00, 4:00 and 4:00 (`80:E97B-E98C`), one second per 60 passes (`80:E990-E9E2`), against at most 3600 passes; no demo dies (verified below) |
| `80:EAA9-EAAC` | Start (`$0240` bit 12) while `$0204` bit 9 is set, which only the attract demo's `$8300` sets (`80:88C5-88C8`) | ends it on a player's Start: the pause (`80:8795`) reads `$0240` as the kernel read the pad, before `80:8B34` (`80:8798`) puts the record there, and no record can hold bit 12 (`80:8B0F-8B1F`) |
| `80:EB9F-EBA5` | the pause's `82:AB17` menu returns negative | unreachable: with bit 9 set a Start press returns at `80:EAAF`, before the pause can start (`80:EAB8-EAC6`) |

So with no one at the pad a built-in demo ends at the exit or in a death;
which of the two is decided by the play its records produce, which only a
run of the game shows: all three end at the exit (verified below). The
data agree: the counts of records 0-85 of demo 0, 0-145 of demo 1 and
0-37 of demo 2 add up to 1792, 3600 and 856, the passes on which
`80:A903` set bit 15, and the record after them, never read, has count
byte 0 in all three (`8D:FFFD`, `9C:9CDC`, `95:FFFE`). The attract path
does not look at bit 14: `80:86FC` returns to `80:88E4` and the top level
goes back to the title (`80:8519`).

**Verified** (`mesen/demo_trace.lua`, `mesen/demo_force.lua` choosing the
demo by replacing `$023E` before `82:AAAA`, compared by
`tools/demo_check.py`): every playback call's `$0240` equals the decode —
demo 0: 1792 calls, demo 1: 3600, demo 2: 856, 0 differ.
Playback began 231-233 frames after `$0204` bit 8 was set (the field's
opening). The random state `$023E` did not change during demo 2.
**Verified** (`mesen/demo_end_probe.lua`, no pad input): in each demo the
door was entered (`80:A810`) 191 passes before `80:A903` set bits 14 and
15, on pass and playback call 1792 (demo 0), 3600 (demo 1) and 856 (demo
2), with the pointer at `8D:FFFB`, `9C:9CDA` and `95:FFFC` and the count
at 1; `80:8B2B`, `80:AA2E`, `80:EAAC`, `80:EBA5` and the death start
`80:91C4` never ran, the only CPU writes of `$0203` during the loop were
`80:E664` (every pass, the bit-0 toggle), `80:A810` and `80:A903`, and the
loop was left at `80:87DD` in the same frame.

## Recording ring ($7E:B000)

The ring is `$7E:B000-B7FF`, `$400` words; every offset into it is taken
AND `$07FE`, and the offsets below are ring offsets. It holds one entry
per try, oldest first, each starting with a two-word header. `$7E:AFFC`
(T) is the offset of the oldest header, `$7E:AFFE` (H) of the newest.
`82:C3BD` empties it: offsets 0 and 2 = `$FFFF`, T = H = 0 (at reset,
`80:8036`/`80:803C`, and in the cases below).

| Word | Contents | Written at |
|------|----------|------------|
| E+0 | offset of the previous header; `$FFFF` for the oldest | `82:C507` (`82:C4D9`), `82:C4C6` (`82:C4A5`), `82:C3C2` |
| E+2 | `$FFFF`: no try yet (the newest header between tries). While recording: `$8000` OR the offset of the try's last record. Closed: the offset of the next header | `82:C515`; `82:C49C`, `82:C5A5`, `82:C5F7`, `80:8BB9`, `80:8C2B`; `82:C56C` |
| E+4 | the field word: `$2000 OR (($0204 AND 1) << 12) OR $025B` (`82:C460-C486`); bit 13 cleared when the try is lost (`82:C53D-C552`), bit 13 cleared and bit 14 set when it ends at an exit (`82:C51F-C537`). `$8000` marks a new game (`82:C5B0-C5B3`) | `82:C486`, `82:C552`, `82:C537`, `82:C5B3` |
| E+6 | `$00FF`, a placeholder record: buttons `$FF` match no pad state, so the first recorded frame starts a new record | `82:C5EB` |
| E+8 … | the 2-byte records (buttons, frame count; Pad input), up to the next header | `80:8BA5`, `80:8B68` |

**A try.** At every pass `82:C5BC` (`80:8580`) calls `82:C43E`, which
writes the field word at H+4 and `$8000 OR (H+6)` at H+2
(`82:C460-C49C`), then writes the placeholder at H+6, sets `$0262` = H+6
and H+2 = `$8000 OR (H+6)` again (`82:C5C2-C5F7`). Each field-loop frame
the recorder (`80:8B49-8BBD`; `80:8B34` has the one caller `80:8798`, so
the pause loop, the banner and the ending record nothing) forms
b = `(($0240 >> 8) AND $8F) OR (($0240 AND $A0) >> 1)` (`80:8B4E-8B58`);
when b equals the buttons of the record at `$0262` and its count is below
255 the count goes up (`80:8B5A-8B6C`), otherwise record (b, 1) goes to
`$0262` + 2, which becomes `$0262`, and H+2 = `$8000 OR $0262`
(`80:8B6F-8BB9`). When the field loop ends, `80:8BE7` (`80:8587`; not in
playback, not with `$0262` negative) moves `$0262` and H+2 one slot on,
reserving the slot after the last record (`80:8BF6-8C2B`). Then
`82:C53D` (lost try) or `82:C51F` (exit) sets the field word and, at
`82:C556-C574`: with `$0262` negative the ring is emptied (`82:C575`);
otherwise H+2 loses bit 15, leaving N, the reserved slot's offset, and
`82:C4D9` writes the next header there — N+0 = H, N+2 = `$FFFF` — and
sets H = N (`82:C506-C51E`).

**A new game** (`82:C57A`, `80:854E`) writes an entry with no records:
H+2 = `$8000 OR (H+6)` (`82:C595-C5A5`), H+4 = `$8000` (`82:C5A9-C5B3`),
closed through `82:C53D` like a lost try, so a `$8000` field word
separates the games. If `$0262` is negative then — after a built-in
demo, whose pointer `$0262` is a ROM address `$8000-$FFFF` (Attract demo
selection), or after the recorder gave up (below) — `82:C556-C559`
empties the ring instead, losing the earlier games' tries.

**Room.** Before claiming slots each writer checks whether T is among
them, and if so `82:C4A5` (`82:C4A1` for long calls) drops the oldest
entry: from H it follows the back links to the header whose back link is
T, writes `$FFFF` there and makes it T (`82:C4A5-C4D0`). With one header
left (H = T) it fails: `$0262 = $FFFF`, carry set (`82:C4D1-C4D8`). The
checks and the failures:

| Writer | Slots checked | On failure |
|--------|---------------|------------|
| `82:C43E` | H+2, H+4, H+6 (`82:C440-C453`) | empties the ring and starts again (`82:C45A-C45E`) |
| `82:C57A` | H+2, H+4, H+6 (`82:C57C-C592`) | result not tested |
| `82:C5BC` | H+8, the first record (`82:C5D5-C5E4`) | result not tested |
| recorder | the new record's slot (`80:8B72-8B7F`) | `$00FF` over the last record, an end mark; recording stops (`80:8B85-8B97`) |
| `80:8BE7` | the reserved slot (`80:8BF6-8C02`) | `$0262 = $FFFF`, ring emptied (`80:8C08-8C11`) |
| `82:C4D9` | N+2, N+4 (`82:C4DB-C4F1`) | T = N and the new header's back link `$FFFF`: the try just closed is dropped (`82:C4F6-C4FF`) |

So a try that needs the whole ring is never kept: after the recorder's
end mark `$0262` stays negative and `82:C556` empties the ring when the
try ends.

**Readers** (replay menu). `82:C334` counts the tries: the headers on the
back-link chain from H, less one when H+2 is `$FFFF`; new-game entries
count too (`82:C334-C35D`; a chain of `$200` empties the ring,
`82:C361`). `82:C366` takes an index i (0 = the newest), follows i back
links and returns `$80` = the header, `$84` = the field word, `$82` = the
bytes from the header to the next header, + 2 while recording and + 2
when bit 13 is set (`82:C366-C3B4`); an empty or missing header returns
`$84 = $FFFF`, carry set (`82:C3B5-C3BC`). `82:B3A5` draws the free
bytes: T minus the offset in H+2 during a try, T − H − 6 between tries
(`82:B3A5-B3D8`). A negative `$84` (a new-game entry or an empty header)
cannot be copied (`82:BB2F-BB31`).

**Copy into save RAM** (`82:C5FE`, the BUFFER item `82:BB1D`): X = the
header + 4, Y = `$82` − 4 (`82:BBB1-BBC5`), so the field word, the
placeholder and the records are copied. The new entry goes after the last
one of the list from `$70:000A` (at `$0C` when the list is empty,
`82:C604-C623`): +0 link 0, +2 length = bytes + `$0C`, +4-+$0B the
name bytes `$7E:5700-5707`, +$0C onward the ring's words
(`82:C64E-C6A9`); the previous last entry's link is pointed at it
(`82:C6CA-C6CE`) and the checksum redone (`82:C2C5`). An entry that would
pass `$70:0800` is cut to fit and V set; with fewer than `$18` bytes free
the copy is refused, carry set (`82:C62D-C63C`). A cut entry's field word
gets bit 13 (`82:C6B0-C6B9`), and whenever bit 13 is set — a cut, or a
try copied while still recording, from the pause's menu — the last word
copied becomes `$00FF`, the end mark that stops playback
(`82:C6BE-C6C9`). A finished try has no end mark; its playback runs
until the field loop ends. Playback starts at the entry + `$0E` with
count 1 (`82:BAD0-BADC`), so the placeholder at +$0E is stepped over and
the first record read is at +$10.

**Not reached.** `82:C3D6-C43D` would close an open try in place (one
holding only its placeholder is discarded, H+2 = `$FFFF`), but nothing
reaches it: the only occurrence of its address in the ROM is its own
`JMP 82:C3D6` (`82:C433`).

**Verified** (`mesen/ring_probe.lua`): the new game at H = 0 left offsets 0, 2, 4 =
`FFFF 0006 8000` and the next header at 6 (`0000 FFFF`); after
`82:C5BC` the try at 6 had H+2 = `$800C`, field word
`$2000`, placeholder `$00FF`, `$0262 = $0C`; after its time-over death
H+2 = `$0022`, field word `$0000`, and the header at `$22` = (`$0006`,
`$FFFF`); its 10 records (`$1200 $1E01 $0500 …`, one of count 255)
expand to exactly the 539 values of b seen at `80:8B4E`; the next try
ended at the forced exit with field word `$4000` and 5 records for its
120 frames. After a built-in attract demo (`$0262 = $FFFB`) the next new
game left H = T = 0 and offsets 0 and 2 `$FFFF`.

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
(bank $81). Known offsets: 4 = the field's number, drawn in decimal by the
banner (`82:C7F4-C837`) and tested by the exit rule (`80:85F1-85F9`); 5 =
music (`80:8571`); `$21-$24` = next field by `$043B & 3`, `$FF` = the
ending (`80:85C8-85DF`).

Layout from the data: the pointer table at `81:F218` has 64 entries and
ends where record 0 begins (`81:F298`); records are `$25` (37) bytes apart.
49 pointers are distinct; the other 15 field numbers point at record 0
(`81:F298`). Record 0's byte 5 is `$04` and bytes `$21-$24` are `01 01 01
01`. The whole record, byte by byte, is in `docs/fields.md` ("Field
record"): the actor and object types, the spawn groups (`$0C-$13`), the
water, the HDMA routine and the rest.

## Open list

Closed here: the top level (Top level and the sections after it), the
back-reference encoding (Decompressor), the writers of `$0201`,
`$0226-$022C`, `$0238/$023A` (NMI, "Who sets"), and the IRQ's purpose (IRQ:
the water line, established in docs/gfx.md "Water"; the old "open" was
stale).

Also closed: the pre-play sequence `82:CAA4` (docs/fields.md "Pre-play
lesson"), and every indirect jump and call the listing could not follow
(docs/port-design.md, "Every indirect transfer, resolved from the ROM";
the entries in `tools/um_entries_static.txt` and `tools/um_entries_ptrs.txt`
carry the evidence for each).

Also closed: the game-over screen's builder `82:DCD7` and frame step
`82:DDAD` (Game over), the credits' drawing `82:D07E-D4A9` (Ending,
"Credits"), `$0202` bit 11 (Ending, "`$0202` bit 11": nothing in the ROM
reads it) and the recording ring's format and management (Recording
ring).

Also closed: reset's signature test, whose two sides leave the same state
(Reset, "The signature test has no effect"); the replay menu's five labels
and bits 14-15 of `$7E:5608` (Replay menu, "The labels' text" and
"`$7E:5608`"); and what ends the built-in demos, the exit door, on the
pass their records end (Pad input, "Built-in demos").

Nothing remains open in this document.

## WRAM (for docs/wram.md)

Cells this document establishes or extends; the sections above have the
detail.

| Address | Size | Meaning | Evidence |
|---------|------|---------|----------|
| `$0080-$0096` | | (adds) credits scratch: `$80` sprite word 1, then a run's first tile × 2; `$82` the character; `$84` x; `$86` y; `$90` string pointer; `$94` slot-cache offset; `$96` line number | `82:D298-D2A6`, `82:D3FC-D47D`, `82:D07E-D0B2`, `82:D0B6-D117` |
| `$0201` | 1 | NMI control. Bit 7: do the uploads (set around each frame loop's yield). Bit 6: without uploads, still `$4200 = $A1` and `$2100 = $0F` (on during field play and the ending, where the water IRQ runs). Bit 4: HUD digit transfers (on from a field's scene init) | `80:81C1`, `80:819D`, `80:8340`; writers under "Who sets `$0201`" |
| `$0202` | 2 | bit 15: ends the field loop; set in it only by the playback end mark, the exit, the death sequence, Start in an attract demo and the pause's `82:AB17` menu. Bit 14: set only with bit 15 when the exit-door counter reaches `$C0` (exit taken). Bit 11: set by the ending, cleared with the whole word (the title's `STZ`); nothing in the ROM reads it. Bit 10: also set when a death starts and by the ending. Bit 9: paused (the camera's look mode) | `80:87D8-87DB`, `80:8B25-8B2B`, `80:AA28-AA2E`, `80:EAA9-EAAC`, `80:EB9F-EBA5`, `80:A8B8-A903`, `80:861A-861D`, `80:EBFB`, `80:91BE-91C4`, `80:EAD2`, `80:EB28`, `80:B269` |
| `$0204` | 2 | bit 0: an item gave a life on this field (cleared at each new field, read only by the recorder). Bit 10: the 5-minute game | `81:9D3F`, `80:8552-8557`, `82:C473`, `80:8540-854B`, `80:85E9-85EF` |
| `$0224` | 2 | line-dot sprite limit: `$0C` from the field set-up, 9 once the exit door is entered; the pause is allowed only at `$0C` | `80:B5ED-B5F2`, `80:A845-A848`, `80:B749-B751`, `80:EAB0-EAB6` |
| `$0226-$022C` | 2 each | OBJ upload requests: `$0226` the player's body frame (`$7FFF`: the `$7E:6000` buffer), `$0228` the rod and death frames, `$022A`/`$022C` the lure's graphics; `$FFFF` at every scene init; bit 15 cleared by the replay-menu teardown's `TRB`s, which sends the last blocks again | `80:A616-A624`, `80:AC67`, `80:A606-A613`, `80:A457-A46B`, `80:B83E-B869`, `80:882E-8837`, `82:AD36-AD42` |
| `$0238/$023A` | 2+2 | CGRAM upload requests: conveyor cycling (`$71`, 6), replay menu (0, `$100`), ending fade (block × `$20`, `$20`) and colours `$F0-$FF` (`$F0`, `$10`); `$0238 = $FFFF` at every scene init | `82:862E-8666`, `82:AB8D-AB99`, `82:AD4E-AD57`, `82:CF98-CFA6`, `82:D01D-D026`, `80:883A` |
| `$0250` | 2 | (adds) game over: the picture's phase, 0 in the builder, + `$30` a frame, AND `$FF` at `$600`; bits 9-10 pick the frame | `82:DD84`, `82:DDB1-DDC7` |
| `$0252` | 2 | session time left in seconds: 1800 per game (300 in the 5-minute game), −1 every 60 field frames, −20 per lost try; at 0 an exit follows exit 0 to the end of its chain | `80:8539-854B`, `80:E990-E9AD`, `80:859A-85A6`, `80:85E4-8613` |
| `$0254-$0256` | 3 | high score, BCD, low byte first; 006158 at power-on | `80:84E1-84EA`, `80:E84A-E864`, `80:E872-E878` |
| `$0257-$0259` | 3 | score, BCD, low byte first; cleared at each new game; `80:E820` adds A (nothing in a demo, `$0204` bit 9), saturating at 999999 | `80:8530-8536`, `80:E820-E846`, `80:E867-E86F` |
| `$025A` | 1 | lives (tries left), BCD: 10 at each new game (the high byte of the 16-bit store `$0259 = $1000`), −1 per lost try, +1 by `80:E8F4` (at most 99); a borrow is the game over | `80:8533-8536`, `80:85AB-85B8`, `80:E8F4-E904`, `80:E92A-E97A` |
| `$0260` | 2 | pause latches: bit 12 "Start was up", bit 13 "Select was up" | `80:EAB8-EAC3`, `80:EB40-EB43`, `80:EB77-EBC2` |
| `$0262` | 2 | (adds) while recording: ring offset of the try's last record (after the field loop, of the reserved slot); `$FFFF` when the ring could not make room; negative at a new game (also after a built-in demo) empties the ring | `82:C5EF`, `80:8B9B`, `80:8C18`, `82:C4D4`, `80:8C0B`, `82:C556-C559` |
| `$0265-$0266` | 2 | (adds) the playback count is 16-bit (`DEC` and stores with M = 0): 1 at the start, the record's count byte at each record (high byte 0), so a count byte of 0 would last 65536 calls | `80:8AF5`, `80:8B0C`, `82:AAEC`, `82:AB10`, `82:BADC` |
| `$0270` | 2 | title cursor (0 START, 1 REPLAY, 2 sound mode), `$FFFF` after the timeout. Also scratch: the banner's X distance, the credits' scroll position | `80:EF45-EF9F`, `80:EC47-EC4A`, `82:C852`, `82:D053` |
| `$0272` | 2 | (title timeout) raised to at least 300 by any menu input; the ending's water-phase counter (240); the banner's Y distance | `80:F023-F031`, `80:8628-862B`, `82:C86F` |
| `$0274` | 2 | title: Select presses (exactly 100 shows "(5 MIN.)" and makes START return `$8000`). Also scratch: the banner's X step, the credits' frame accumulator | `80:EF54`, `80:EC54-EC5C`, `82:C85A`, `82:D040-D04B` |
| `$0276-$027A` | 2 each | the banner's camera walk: Y step, accumulator, larger distance >> 6 (the replay menu uses `$0276/$0278` for its pad repeat) | `82:C877`, `82:C886`, `82:C88E` |
| `$0BC0` | 1 | (adds) `$0F` also from `82:AC3B`; the IRQ keeps writing its last value through the ending's credits | `82:AC3B`, `80:8649-8656` |
| `$1000-$10BF` | 2×96 | (adds) in the ending, the credits' slot table: one word per OBJ tile 0-`$5F`, low byte the character code (`$FF` in a 16×16 character's other three slots), bit 15 used this frame, bit 14 loaded this frame | `82:CFE0-D00C`, `82:D030-D03E`, `82:D2C8-D3C4`, `82:D0BE-D0C7` |
| `$1E40` | 1 | the byte above task 0's top-level stack; 0 from reset; `80:85F1`'s `JSR` to the `RTL` at `80:90AE` takes it as the program bank | `80:8040-806D`, `80:85F1`, `80:90AE` |
| `$7E:5608` | 2 | replay menu, what the save-RAM list shows: bit 15 (row 1 of that list toggles it) the field number instead of each entry's size, applied while bit 14 is set; bit 14 set when the save-RAM list is drawn, cleared when the BUFFER list is; 0 at each visit | `82:AC7B`, `82:B7DB-B7E2`, `82:B70D-B714`, `82:B801-B808`, `82:B75D-B76A`, `82:B793-B7AA` |
| `$7E:6000-617F` | `$60`×4 | (adds) cleared by the exit-door sequence, redrawn by the death sequence's `80:ACAE` | `80:A8C8-A8DD`, `80:AC5E` |
| `$7E:AFFC` | 2 | recording ring: offset of the oldest try's header (T) | `82:C3CD`, `82:C4CB`, `82:C4F8`, `82:C4A5-C4B2` |
| `$7E:AFFE` | 2 | recording ring: offset of the newest header (H) | `82:C3D1`, `82:C51A`, `82:C440`, `80:8BA9` |
| `$7E:B000-B7FF` | `$400`×2 | recording ring, offsets AND `$07FE`: per try a header (back link, end or forward link), the field word, the `$00FF` placeholder, the records (Recording ring) | `82:C3BD-C5FB`, `80:8B49-8BBD`, `80:8BE7-8C2B` |
| `$7E:C000-CBFF` | 32×96 | the credits' glyph buffer: OBJ tile t at + 32·t, sent to VRAM word 16·t when loaded | `82:CFE8-CFF4`, `82:D31C-D34A`, `82:D3B3-D3FA`, `82:D0E3-D10B` |
| `$7E:CC00-CDFF` | 64×8 | the credits' slot cache: per line (number AND 7) and character position, the slot used last | `82:CFF6-D002`, `82:D29E-D2A6`, `82:D2EE-D2F0`, `82:D327` |