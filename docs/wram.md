# WRAM map

Every WRAM cell the other documents establish, collected here. The
subsystem documents keep the detail — bit tables, per-frame order, the
routines that read each cell — and are the place to change a meaning:
[physics.md](physics.md) (player, line, camera, map cells, kind tables),
[gfx.md](gfx.md) (decompressor scratch, tile upload, HDMA tables,
palettes), [fields.md](fields.md) (field record copies, actors, objects,
water, the time limit), [audio.md](audio.md) and
[audio-port.md](audio-port.md) (the sound driver's work area and requests),
[disasm.md](disasm.md) (kernel, NMI, IRQ, input, title, demo) and
[video-design.md](video-design.md) (OAM, HDMA and HUD use).

Bank `$7E` unless noted (the game runs with DB=$80 and D=$0000, so `$0000-
$1FFF` is the low-RAM mirror). Each row cites the code that reads or writes
it; meanings stay "open" until a writer and a reader both agree. Where a
document states something without a ROM citation of its own, that document
is cited instead.

Reset clears `$7E:0000-17FF`, `$7E:1A02-7FFF` and all of `$7F`, so
`$1800-$1A01` — the sound driver's work area — survives a warm boot
(`80:8040-806D`).

## Direct page (`$0000-$00FF`)

The decompressor, the demo playback pointer and the play code reuse the
same direct-page bytes; the rows below name every use each document
establishes, and the Evidence column says which code each belongs to.

| Address | Size | Meaning | Evidence |
|---------|------|---------|----------|
| `$0000-$007F` | | no store with D = 0 in field play (direct operands: only `STA $08`, `81:BAA4`; none of the 1014 indexed direct-page stores can address it, docs/physics.md §4 "Phase plates"; a write watch saw none). `82:924E` (`LDA $00,X`) reads the word at `$0000 + o` (0) as a cell index where `82:9245` reads the run's first cell from `$7E:5800,X`, so the plates of fields `$0F`, `$25`, `$26`, `$3A` clear the kind bits of map row 0, not their own cells (docs/physics.md §4) | `82:924E`, `81:BAA4`, `80:8040-806D` |
| `$0080-$0082` | 3 | decompressor source pointer; also the 24-bit demo-input pointer during playback | `80:8F39-8F3D`, `80:8AEB-8B31` |
| `$0080-$008E` | | `81:97CA`: `$80`/`$82` floor/ceiling candidate y, `$84` biased \|vx\|, `$88`/`$8A` biased distances, `$8C` result (wall bits), `$8E` old y | `81:97CF-98D0` |
| `$0080-$008A` | | box test `81:950E`: `$80-$82` cell pointer, `$83` row start, `$84` pixel column, `$85` end of the shape's column entries, `$86`/`$87` first/last row masks, `$88` rows left, `$89` cell rows, `$8A` pixel row; the second mover `81:9324` uses `$80`/`$81` as the push distances | `81:9535-9617`, `81:937F-93A7` |
| `$0080-$0096` | | credits (ending): `$80` sprite word 1, then a run's first tile × 2; `$82` the character; `$84` x; `$86` y; `$90` string pointer; `$94` slot-cache offset; `$96` line number | `82:D298-D2A6`, `82:D3FC-D47D`, `82:D07E-D0B2`, `82:D0B6-D117` |
| `$0080` | 2 | floor movement: acceleration toward the conveyor speed (8, or 1 when slippery) | `80:98E9-9B66` |
| `$0082` | 2 | floor movement: animation speed, `\|x − $8000\| · 3 / 2` | `80:98E9-9B66` |
| `$0082` | 2 | spawn: the group's actor slot 1-4 for `81:CDF0`; then `81:CD23`'s result Y | `81:CC28`, `81:CDF2`, `81:CD74` |
| `$0083-$0085` | 3 | decompressor callback address | `80:8F8F`, `80:AF9E` |
| `$0084` | 2 | floor movement: base (conveyor) speed `$0450[2k]`, 10.6 | `80:98E9-9B66`, `80:9928-9947` |
| `$0086` | 2 | decompressor: bytes until the callback | `80:8F84`, `80:AFAB` |
| `$0086` | 2 | floor movement: walk step (`$10`, or 4 when slippery, 0 when walking is disabled) | `80:98E9-9B66`, `80:99C8-99F9` |
| `$0086` | 2 | line solver input: bit 15 runs the lure part in the `$8000` state and SEARCH; otherwise TURN45's target angle; the segment trace overwrites it with \|dy\| (docs/physics.md §5) | `80:D3AE`, `80:DA15`, `80:DAD2`, `80:C06F`, `80:C1DF`, `80:D50B`, `80:D59E`, `80:DE1D` |
| `$0088/$008A`, `$008C/$008E` | 2 each | segment trace `80:DDE9` input: start pixel, end pixel | `80:C89A-C8A6`, `80:D307-D318`, `80:DC21-DC28` |
| `$0083`, `$0085-$008E`, `$0094`, `$00C0/$00C2`, `$00CC/$00CE` | | move with collision `81:8B82`: `$88`/`$8A` body x0 / top y being placed, `$8C`/`$8E` the same at entry, `$83` largest floor kind, `$85-$87` floor cells' `shape·8 + row`, `$94` map index, `$C0`/`$C2` column masks, `$CC` row-in-cell source, `$CE` target y | `81:8B8F`, `81:8BB0`, `81:8BBB`, `81:8BC0`, `81:8BC6`, `81:8BF1`, `81:8C3D`, `81:8CDD`, `81:8E2D-8E6F`, `81:8F17` |
| `$0088/$0089` | 1+1 | decompressor flag byte / flags left | `80:8F5B-8F5F` |
| `$008A` | 2 | decompressor copy count | `80:8FC8`, `80:900D` |
| `$008C` | 1 | decompressor copy control byte | `80:8F9E` |
| `$008E` | 2 | camera routine: `$0212` before this frame's move, for the BG1 row test | `80:B25F`, `80:B3DB`, `80:B3E7`; `82:C9D8` (pre-play pan) |
| `$0090` | 2 | decompressor output offset in `$7E` | `80:8F41`, callbacks |
| `$0090` | 2 | object pointer (= `$0400` for the player) for `81:D3A8` and friends | `80:9794-97AC` |
| `$0092` | 2 | decompressor history ring index | `80:8F82`, `80:8FF3` |
| `$0092` | 2 | spawn: address of the new actor | `81:CCCD`, `81:CDF0`, `81:CE4E` |
| `$0094` | 2 | tile upload VRAM word address | `80:AF33`, `80:AF52` |
| `$0096` | 2 | tile chunk index across both theme streams | `80:AF35`, `80:AF3A` |
| `$0096` | 2 | line update: saved S for the abort path `80:BE93` | `80:BEA2`, `80:BE93` |
| `$00A0-$00AA` | 2 each | object work copy: `$A0` flags, `$A2` foot offset, `$A4`/`$A6` X/Y, `$A8`/`$AA` velocity. Used by the player (copy of `$0400-$040A`) and by each actor slot (copy of its `+$00-$0A`) | `80:9794-97AC`, `80:9E29-9E41`, `81:9AC3` |
| `$00C0-$00CF` | 16 | decompressor history ring | `80:8F45`, `80:8F79` |
| `$00C0/$00C2` | 2 each | line solver: the segment trace's first solid pixel (carry set); input of the corner finder, `80:D19E` and `80:DD35` | `80:E25F-E280`, `80:E144-E176`, `80:E1D1-E204` |
| `$00CA` | 2 | `81:8B82` result flags: 15 floor (bits 8-10 = the largest kind among the floor cells, OR'ed across passes), 14 ceiling, 13/12 wall left/right, 7/6 slope, 0 could not be placed (docs/physics.md §4, result table) | `81:8B87-9066`, `81:8E71-8E73` |
| `$00C8-$00DE` | | second mover `81:9324`: `$C8` x, `$CA` y being placed, `$CC`/`$CE` box left/top (also `81:950E`'s input), `$D0` box top for the row, `$DA`/`$DC` target y and its box top, `$DE` result (15 pushed up, 14 pushed down, 13/12 wall moving left/right, 0 stopped) | `81:9329-9343`, `81:9353-935F`, `81:9513`, `81:945D-94B8` |
| `$00D0-$00DE` | | line solver, corner finder: `$D0` direction sector, `$D2` walk index, `$D4` placement index, `$D8`/`$DA` corner pixel (pivot), `$DC`/`$DE` new node position (also the cut point) | `80:CC5F`, `80:CC71`, `80:CFC4`, `80:CF94`, `80:CFB5`, `80:CFCC`, `80:CFD4`, `80:CB86-CB8C` |
| `$00E0-$00E3` | 1 each | `81:950E`: solid rows of each cell row of the 12 × 12 box, then a 0 | `81:9600`, `81:9617-9619`, `81:94F0` |
| `$00F8-$00FF` | 8 | line solver: the segment trace's 8 column masks of the current cell (it runs after the player update, so the player's copies below are dead by then) | `80:E2B5-E2DC` |
| `$00F8/$00F9` | 2 | player's copy of `$0240` at entry; zeroed while knockback runs | `80:9748-9750`, `80:9761` |
| `$00FA` | 2 | player's copy of `$0244` (new presses) at entry | `80:9748-9750` |
| `$00FE` | 2 | bit 15 set by `80:94C7` this frame: skip walking | `80:94C7` |
| `$00FF` | 2 | bit 7 set by the ladder/door entry `80:94C7` | `80:94C7` |

Direct page is 0 everywhere except `80:BD28-BD69`, which runs with
`D = $1000 + ($021E >> 10)` and clears an object record through it
(`80:BD27-BD69`, `tools/recomp65816.py`).

No code uses `$0034` itself: the ledge climb adds the constant `#$0034`
(`80:965D`), and the knockback's `LDA $34,X` runs with X = `$0400`
(`80:9DBD-9DBF`), so it reads `$0434`.

## Kernel, NMI and IRQ

| Address | Size | Meaning | Evidence |
|---------|------|---------|----------|
| `$0200` | 1 | frame counter, `INC` every NMI | `80:81BE`; kernel waits on it `80:80EA` |
| `$0201` | 1 | NMI control, cleared at reset. Bit 7: do the uploads (set around each frame loop's yield). Bit 6: without uploads, still `$4200 = $A1` and `$2100 = $0F` (on during field play and the ending, where the water IRQ runs). Bit 4: the `$0300` HUD digit transfers, 32 bytes a frame (on from a field's scene init). Writers: docs/disasm.md "Who sets `$0201`" | `80:81C1`, `80:819D`, `80:8340`, `80:8343`, `80:80C9-80DC` |
| `$0208` | 8 | warm-boot signature (copy of `80:845C`) | `80:8029`, `80:8074` |
| `$0BC0` | 1 | value the IRQ writes to `$2100`: `$0A` on odd play frames, 8 on even ones; `$0F` on the replay menu (`82:AC3B`). The IRQ keeps writing its last value through the ending's credits | `80:8457`, `80:8453-8456`, `80:E655`, `80:E66D`, `82:AC3B`, `80:8649-8656`; docs/gfx.md, docs/video-design.md §7 |
| `$1E38-$1F37` | 64×4 | task stacks | `80:808D` |
| `$1E3D` | 2 | task 0's RTL address, replaced by reset with `$84DE` so task 0 starts at `80:84DF` | `80:808D-80B3` |
| `$1E40` | 1 | the byte above task 0's top-level stack; 0 from reset; `80:85F1`'s `JSR` to the `RTL` at `80:90AE` takes it as the program bank (docs/disasm.md) | `80:8040-806D`, `80:85F1`, `80:90AE` |
| `$1F00-$1F07` | 2×4 | task saved S | `80:80A1`, `80:8187` |
| `$1F10` | 2 | pointer to current task's S slot | `80:816B`, `80:8183` |
| `$1F12` | 2 | kernel S while a task runs | `80:816E`, `80:8189` |

On a frame whose work overruns, the original takes two NMIs and `$0200`
advances by 2; the port takes one NMI per frame (docs/port-design.md,
"Attract loop, 16000 frames").

## Input

| Address | Size | Meaning | Evidence |
|---------|------|---------|----------|
| `$0240` | 2 | pad 1 (Y merged into A, X into B); replaced by the demo in playback, frozen while `$0202` bit 8 is set | `80:80FB`, `80:8B1F`, `80:8B34` |
| `$0242` | 2 | pad 2 | `80:810F` |
| `$0244` | 2 | pad 1 new presses | `80:8BC8` |
| `$0246` | 2 | pad 2 new presses | `80:8BDA` |
| `$0248` | 2 | NOT pad 1, previous frame | `80:8BD1` |
| `$024A` | 2 | NOT pad 2, previous frame (`$FFFF` at boot) | `80:80E2`, `80:8BE3` |
| `$024C` | 2 | copy of pad 1; the camera's pan and look input | `80:8137`, `80:B264` |
| `$024E` | 2 | copy of pad 2 | `80:813D` |

Pad bit assignments are in docs/physics.md §2 and docs/disasm.md
("Pad input").

## Game state and the top level

| Address | Size | Meaning | Evidence |
|---------|------|---------|----------|
| `$0202` | 2 | state flags. Bit 15 stops the title timeout and ends the field's frame loop (`80:87D8-87DB`); in the loop only the playback end mark, the exit, the death sequence, Start in an attract demo and the pause's replay menu set it (all three built-in demos end at the exit). Bit 14: set only with bit 15 when the exit-door counter reaches `$C0` (exit taken). Bit 11: set by the ending, cleared only with the whole word (the title's `STZ`); nothing in the ROM reads it. Bit 10: set when a death starts, on entering the exit door and by the ending. Bit 9: paused (the dpad pans the camera), set in the pause handler `80:EA95`. Bit 8 freezes `$0240`. Bit 1: shows the hidden exit door, set by actor type `$30` (`81:B849`, fields `$08`, `$3B`) and types `$39`/`$3B` (`81:C731`, fields `$3D`, `$3C`). Bit 0 toggled every play frame by the water routine | `80:EC3D`, `80:858C`, `80:877B-87DB`, `80:8B25-8B2B`, `80:AA28-AA2E`, `80:EAA9-EAAC`, `80:EB9F-EBA5`, `80:A8B8-A903`, `80:861A-861D`, `80:EBFB`, `80:91BE-91C4`, `80:A7EA`, `80:EAD2`, `80:EB28`, `80:B264-B31D`, `80:8B34`, `81:B8D2-B8D5`, `81:C76C-C76F`, `82:A38D`, `80:E65C` |
| `$0204` | 2 | flags: `$8000` at play start. Bit 10: the 5-minute game. Bit 9: a demo is running (Start ends it); bit 8: demo playback; the attract selection sets `$8300` with bit 0 from bit 12 of its result. Bit 0: an item gave a life on this field (cleared at each new field, read only by the recorder) | `80:852D`, `80:8540-854B`, `80:85E9-85EF`, `80:EA95`, `80:8B34`, `80:88B2`, `81:9D3F`, `80:8552-8557`, `82:C473` |
| `$0250` | 2 | title frame count; the field loop's frame counter, `INC` per play frame (the moving-water routine takes its sine phase from it); the pre-play lesson's frame count (minus the frames left); game over: the picture's phase, + `$30` a frame, bits 9-10 pick the frame | `80:EC2E`, `80:8792`, `80:9868`, `80:E603-E64B`, `82:CC29`, `82:CD13`, `82:DD84`, `82:DDB1-DDC7` |
| `$0252` | 2 | session time left in seconds: 1800 per game (300 in the 5-minute game), −1 every 60 field frames, −20 per lost try, floor 0; at 0 an exit follows exit 0 to the end of its chain (the continue rule, with record byte 4) | `80:8539-854B`, `80:E990-E9AD`, `80:859A-85A6`, `80:85E4-8613` |
| `$0254-$0256` | 3 | high score, BCD, low byte first; 006158 at power-on | `80:84E1-84EA`, `80:E84A-E864`, `80:E872-E878` |
| `$0257-$0259` | 3 | score, BCD, low byte first; cleared at each new game; `80:E820` adds A (nothing in a demo), saturating at 999999 | `80:8530-8536`, `80:E820-E846`, `80:E867-E86F` |
| `$025A` | 1 | lives (tries left), BCD: 10 at each new game (the high byte of the 16-bit store `$0259 = $1000`), −1 per lost try, +1 by `80:E8F4` (at most 99); a borrow is the game over (`80:85BB` → `82:DC3A`) | `80:8533-8536`, `80:85AB-85B8`, `80:E8F4-E904`, `80:E92A-E97A` |
| `$025B` | 1 | current field number; set from the title's result, from the attract-demo selection and from the exit taken | `80:8511`, `80:9086`, `80:84FC`, `80:88B2`, `80:85DC` |
| `$025C` | 1 | bits 0-3: perch spot n on the player taken by a `81:DD6D` creature (`81:E2C7[4n]` = `1 << n`); cleared by each `81:D179` init, set when one settles, cleared when it leaves | `81:D1BA`, `81:DE46`, `81:E02E`, `81:E294` |
| `$0260` | 2 | pause latches: bit 12 "Start was up", bit 13 "Select was up" | `80:EAB8-EAC3`, `80:EB40-EB43`, `80:EB77-EBC2` |
| `$0267/$0269` | 2+2 | pre-play lesson: script record address in bank `$82` / frames left in it | `82:CC2C-CC32`, `82:CD66-CD7C` |
| `$0270` | 2 | title cursor (0 START, 1 REPLAY, 2 sound mode), `$FFFF` after the timeout. Also: the start banner's X distance; the pre-play lesson's NOT of the last frame's `$0240`; in the ending, the credits counter (+1 every second frame; at `$0D00` the music fade, at `$0D78` the end) | `80:EF45-EF9F`, `80:EC47-EC4A`, `82:C852`, `82:CC84`, `82:CCB5-CCC2`, `82:CFE2`, `82:D053-D073` |
| `$0272` | 2 | title timeout, 1500 frames, raised to at least 300 by any menu input. Also counted down by the ending (240 frames of the water routine), the start banner's Y distance, and read as the divisor bound `min($0272 + 3, 255)` in the attract-demo selection, which clears it to 0 only when save RAM is **not** valid (`82:C1E5` returns carry *clear* when it is valid — `82:C2B5` `CLC` against `82:C2B8` `SEC` — so the `BCC` at `82:AAA0` skips the `STZ $0272`) | `80:EC07`, `80:EC42`, `80:F023-F031`, `80:8618-86F9`, `80:8628-862B`, `80:8656`, `82:C86F`, `82:AAA0-AACE`, `82:C2B1-C2B9` |
| `$0274` | 2 | title: Select presses (exactly 100 shows "(5 MIN.)" and makes START return `$8000`). Also: the start banner's X step; in the ending, + `$80` a frame, a carry into its high byte steps `$0270` | `80:EF54`, `80:EC54-EC5C`, `82:C85A`, `82:CFE5`, `82:D040-D051` |
| `$0276-$027A` | 2 each | the start banner's camera walk: Y step, accumulator, larger distance >> 6 (the replay menu uses `$0276/$0278` for its pad repeat) | `82:C877`, `82:C886`, `82:C88E` |

## Random numbers

| Address | Size | Meaning | Evidence |
|---------|------|---------|----------|
| `$023C` | 2 | second random state (the algorithm of `81:D361`), seeded with the field number at set-up and stepped by `81:D346`; used by the spawn waves, the spawn-cell inits and the `$0A00` objects | `81:D278`, `81:D346-D360` |
| `$023E` | 2 | random number state (16-bit; the title loop draws once a frame, the attract selection once) | `81:D363`, `81:D378`, `80:EC37`, `82:AAAE-AACE` |

## Demo playback and recording

| Address | Size | Meaning | Evidence |
|---------|------|---------|----------|
| `$0262` | 2 | demo input pointer (16-bit part); ≥ 0 selects recording when playback is off. While recording: ring offset of the try's last record (after the field loop, of the reserved slot); `$FFFF` when the ring could not make room; negative at a new game (also right after a built-in demo) empties the ring | `82:AAE6`, `80:8B49`, `82:C5EF`, `80:8B9B`, `80:8C18`, `82:C4D4`, `80:8C0B`, `82:C556-C559` |
| `$0264` | 1 | demo input bank | `82:AAE0` |
| `$0265-$0266` | 2 | demo input count, 16-bit (`DEC` and stores with M = 0): 1 at the start, then each record's count byte (high byte 0); at 0 the pointer advances by 2 and the next record is read, word `$00FF` ends the demo. A count byte of 0 would last 65536 calls | `82:AAEC`, `82:AB10`, `82:BADC`, `80:8AF5`, `80:8B0C`, `80:8AEB-8B31` |
| `$7E:AFFC` | 2 | recording ring: offset of the oldest try's header; 0 at boot | `82:C3CD`, `82:C4CB`, `82:C4F8`, `82:C4A5-C4B2` |
| `$7E:AFFE` | 2 | recording ring: offset of the newest try's header; 0 at boot | `82:C3D1`, `82:C51A`, `82:C440`, `80:8BA9` |
| `$7E:B000-B7FF` | `$400`×2 | recording ring, offsets AND `$07FE`: per try a header (back link, then the end or forward link), the field word, the `$00FF` placeholder, then the 2-byte records; `$B000`/`$B002` = `$FFFF` at boot (format: docs/disasm.md "Recording ring") | `82:C3BD-C5FB`, `80:8B49-8BBD`, `80:8BE7-8C2B` |

## Camera and BG scroll

| Address | Size | Meaning | Evidence |
|---------|------|---------|----------|
| `$0210` | 2 | BG1 H scroll → `$210D`; camera X `>> 6` | `80:83AE`, `80:B31D` |
| `$0212` | 2 | BG1 V scroll + 1 → `$210E`; camera Y `>> 6` | `80:83BA`, `80:B3D3` |
| `$0214` | 2 | camera X `& $FFC0` | `80:B314` |
| `$0216` | 2 | camera Y `& $FFC0` | `80:B3CA` |
| `$0218` | 2 | camera X, 10.6, clamped `0..$4000` | `80:B30E` |
| `$021A` | 2 | camera Y, 10.6 (no bias), clamped `0..$4800` | `80:B3C4` |
| `$0232` | 2 | camera horizontal pan counter (cap `$2F`) | `80:B29A` |
| `$0234` | 2 | camera vertical pan counter (cap `$27`) | `80:B34F` |

When the scroll crosses an 8-px row `80:B3D8-B427` queues one tilemap row
from `$7E:2000` in two halves (`80:B40A`, `80:B415-B423`, through
`80:8AA4`; docs/gfx.md).

## NMI upload queues and PPU shadows

| Address | Size | Meaning | Evidence |
|---------|------|---------|----------|
| `$021C` | 1 | HDMA enable shadow → `$420C`: `$E0` in play, `$20` on the title and at play end, 0 at reset | `80:83D2`, `80:E564`, `80:EBE1`, `80:86A3`, `80:80C9-80DC` |
| `$021E` | 2 | line dot sprites used this frame | `80:B611`, `80:BCB7` |
| `$0220` | 2 | end VRAM word of this frame's line-dot characters: the NMI sends `$10`-byte steps from `$00:1000` to VRAM words `$0040/$0140/$0050/$0150`, … while below it, then clears it. Set to `$60 + 32 × min($021E, $0224)`, at most `$0100` (0 = nothing) | `80:B749-B76B`, `80:82E0-833D`, `80:B608` |
| `$0222` | 2 | the rest above `$0100`: when non-zero the NMI runs the transfers again from VRAM word `$0240` up to it | `80:B761-B765`, `80:832D-833B`, `80:B60B` |
| `$0224` | 2 | line-dot sprite cap: `$0C` from the field set-up, 9 once the exit door is entered; the pause is allowed only at `$0C` | `80:B5ED-B5F2`, `80:A845-A848`, `80:B749-B751`, `80:EAB0-EAB6` |
| `$0226` | 2 | VRAM block upload request (bit 15 = done, `$FFFF` at every scene init): 4×`$60` bytes to VRAM `$0010/$0110/$0210/$0310`, the player's body frame; source `$7E:6000` for the request `$7FFF` (the NMI ORs in bit 15 and compares with `$FFFF`, `80:81F1-81FA`), else `$8F:v` | `80:81EC-8247`, `80:A616-A624`, `80:AC67` |
| `$0228` | 2 | VRAM block upload request (bit 15 = done): 2×`$40` bytes to `$0400/$0500` from `$99:(v+$5049)`: the rod and death frames. `$0229` is its flag byte | `80:824A-827D`, `80:A606-A613`; docs/port-design.md |
| `$022A` | 2 | VRAM block upload request (bit 15 = done): 2×`$40` bytes to `$0420/$0520` from `$9B:(v+$59AF)`: the lure's graphics. `$022B` is its flag byte | `80:8280-82B3`, `80:A457-A46B`, `80:B83E-B869`; docs/port-design.md |
| `$022C` | 2 | VRAM block upload request (bit 15 = done): `$20` bytes to `$0100` from `$9B:(v+$59AF)`: the lure's graphics | `80:82B6-82DD`, `80:B83E-B869` |
| `$022E` | 2 | first BG1 field tile (`$03F2 − count`) | `80:AFBE`, `80:AF2C` |
| `$0230` | 2 | top of actor tiles (must be < `$022E`) | `81:EDCD`, `80:873D` |
| `$0236` | 2 | OAM address → `$2102`: `($027E & $1FC) >> 1`, so the frontmost sprite is entry `$027E / 4`; 0 at the start of the OAM build | `80:83C7`, `80:9066-906D`, `80:9036` |
| `$0238` | 2 | CGRAM upload: first colour (bit 15 = done; `$FFFF` at every scene init) | `80:8380`, `80:837E`, `80:883A` |
| `$023A` | 2 | CGRAM upload: colour count. Requesters: the conveyor cycling (`$71`, 6), the replay menu (0, `$100`), the ending's fade (block × `$20`, `$20`) and colours `$F0-$FF` (`$F0`, `$10`) | `80:839C`, `82:862E-8666`, `82:AB8D-AB99`, `82:AD4E-AD57`, `82:CF98-CFA6`, `82:D01D-D026` |
| `$027C` | 2 | OAM builder low bound, `$60` at the start of the build | `80:9036` |
| `$027E` | 2 | OAM builder high bound, `$200` at the start of the build | `80:9036` |
| `$0280-$02F1` | 7/entry | VRAM transfer queue (size, VRAM addr, 24-bit src; size 0 ends) | `80:83EC` |
| `$02F2` | 2 | VRAM queue write pointer (reset to `$0280`) | `80:842D`, `80:83EC` |
| `$0300` | 32 | HUD digit words uploaded when `$0201` bit 4 is set: 6 words to BG3 map word `$05A7` (score), 4 to `$05B8` (time), 6 to `$05F6` (high score) | `80:8340-837B`; docs/video-design.md §4 |
| `$1000` | | source of the `$0220`/`$0222` OBJ character transfers (the line dots' characters), planes 0-1 only, up to 512 bytes a frame | `80:82E0-833D`; docs/video-design.md §5 |
| `$1000-$10BF` | 2×96 | in the ending, the credits' slot table: one word per OBJ tile 0-`$5F`, low byte the character code (`$FF` in a 16×16 character's other three slots), bit 15 used this frame, bit 14 loaded this frame | `82:CFE0-D00C`, `82:D030-D03E`, `82:D2C8-D3C4`, `82:D0BE-D0C7` |
| `$1BE0` | 544 | OAM shadow, DMA'd to `$2104` every frame. Entries 0-23 are fixed users: the lure at `$1BE0`/`$1BE4`, then the line dots, then the player at 16-23; `80:905C` clears the slot table `$1BE0,X` | `80:81D3`, `80:81C6-81E4`, `80:B61C`, `80:905C` |

docs/disasm.md lists every writer of `$0201`, `$0226-$022C` and
`$0238/$023A`. Every scene init stores `$FFFF` in `$0226-$022C` and
`$0238` (`80:882B-883A`), and the replay menu's teardown clears bit 15 of
`$0226-$022C` (`LDA #$8000` and four `TRB`s, `82:AD36-AD42`), so the NMI
sends the current frames again.

`80:81DC` loads the OAM DMA size with the immediate `#$0220` (544 bytes);
that is not the cell `$0220`.

## Player (`$0400-$043F`)

| Address | Size | Meaning | Evidence |
|---------|------|---------|----------|
| `$0400` | 2 | player state flags: 15 active, 0 facing left (bit 0 also set from the start cell), 1 on floor, 2 walking, 4 ladder top pose, 5 ladder column parity, 6/7 slope under the feet, 8-10 kind of the floor cell, 11 on a ladder, 12 climbing a ledge (table in docs/physics.md §3) | `80:90B9`, `80:9E2D`, `80:B0E1-B0E9`, `80:90B3` |
| `$0402` | 2 | foot offset for collision (10.6), written by `81:8B82` on every call: 0 flat, `$40` no floor, `min(e, 3) << 6` or `$80` on a one-sided slope | `81:8BC8`, `81:8FB3-8FC7`, `81:8FDE-8FE1`, `80:941E` |
| `$0404` | 2 | X, unsigned 10.6 (start position from the start cell via `82:8000`) | `80:9E35`, `80:9E43`, `80:B0FE` |
| `$0406` | 2 | Y, 10.6 + `$4000` (start position from the start cell) | `80:9E39`, `80:9E4F`, `80:B103` |
| `$0408` | 2 | X velocity, signed 10.6 per frame | `80:9B7F`, `80:9E3D` |
| `$040A` | 2 | Y velocity, signed 10.6 per frame (+ = down) | `80:9830`, `80:9E41` |
| `$040C` | 2 | pixel X = `$0404 >> 6` | `80:9E4C` |
| `$040E` | 2 | pixel Y = `($0406 >> 6) − $100` | `80:9E5C` |
| `$0410` | 2 | player half-width for actor contact, 6 (its only writer) | `80:90D4`, `81:9B59` |
| `$0412` | 2 | player half-height for actor contact, 10 (its only writer) | `80:90DA`, `81:9B79` |
| `$0420` | 2 | animation frame (even; index into the sprite tables `80:9F3F`, `80:9FD9`, `80:A073`, `80:A10D`, `80:A1A7`, `80:A241`, `80:A2DB`); the knockback writes it as `STA $20,X` with X = `$0400` | `80:A616-A6B7`, `80:98E3`, `80:9DE7`, `80:9DFE` |
| `$0424` | 2 | walk animation phase, `+= $82` per frame, wraps at `$0C00` | `80:9B23`, `80:9B31` |
| `$0426` | 2 | crouch / landing counter | `80:98E9`, `80:98CF`, `80:98D8` |
| `$0428` | 2 | air speed limit, `$20..$60` (from ground speed) | `80:9ACD`, `80:9888`, `80:9ADD` |
| `$042A` | 2 | accumulated upward line pull while crouched | `80:9C30`, `80:9C4A` |
| `$042C` | 2 | this frame's line pull, X, signed 10.6 | `80:A43E` |
| `$042E` | 2 | this frame's line pull, Y, signed 10.6 | `80:A43E` |
| `$0430` | 2 | copy of Y velocity at entry | `80:97A4` |
| `$0432` | 2 | lure-rod frame index (sprite) | `80:A603` |
| `$0434` | 2 | knockback: low byte = frames, high byte = kind (`$78` or `$178` from `80:91D4`); read by the knockback's sprite code as `$34,X` | `80:9752-9788`, `80:9767`, `80:9225`, `80:9DBF` |
| `$0436` | 2 | ledge-climb progress `0..$27`, then an 8-frame cooldown; no ladder code touches it | `80:9613`, `80:969E`, `80:97BE-97C3`, `80:9CD0`, `80:9DB6` |
| `$0438` | 2 | invulnerability frames, `DEC` per frame (`$3C` from `80:91D4`; set to 2 by a hit while it, `$043A` or `$043C` runs) | `80:978A`, `80:978F`, `80:91E5`, `80:923C` |
| `$043A` | 2 | exit-door sequence (low byte counts, high byte = exit index `$043B`) | `80:A82B`, `80:A84B` |
| `$043B` | 1 | low 2 bits pick the exit (field bytes `$21-$24`); the door's index in the 4-entry list `$04C2` | `80:85CB`, `80:A7EA` |
| `$043C` | 2 | death sequence: low byte frames left, high byte the path (0 fall, 1 crushed, `$FF` hop) | `80:91CD`, `80:AA00-AA25` |
| `$043E` | 1 | death sub-state (fall frame counter, crushed free rows, hop phase in bits 0-1); no exit-door code touches it; the crushed path stores it as a word, clearing `$043F` | `80:AAFD`, `80:ABF6`, `80:AC4C`, `80:AC53`, `80:AA3B-AA6E` |
| `$043F` | 1 | walk-release timer (8) | `80:99C8-99F9`, `80:99F6` |

## Field kind tables, actors' and objects' definitions (`$0440-$04C9`)

| Address | Size | Meaning | Evidence |
|---------|------|---------|----------|
| `$0440-$044F` | 2×8 | vertical motion of kind-k cells, px per frame (moving floors) | `82:8041`, `80:D3CC`, `80:D71B`, `80:C259` |
| `$0450-$045F` | 2×8 | horizontal speed, 10.6 (conveyors) | `82:803E`, `80:990F`, `80:913B` |
| `$0460-$046F` | 2×8 | whole-pixel step from `$0450` this frame | `82:812D`, `82:80FB-812D` |
| `$0470-$0477` | 1×8 | kind flags: bit 0 line cutter, 2 water current, 3 no slope nudge, 5 lure bounces off (not hookable), 6 slippery / also skips `82:80F3`, 7 hazard | `82:804E`, `80:C08B`, `80:992B`, `80:9949`, `80:9923`, `80:9E1F`, `80:C8BB` |
| `$0478-$047F` | 1×8 | sub-pixel accumulator for `$0460` | `82:8112`, `82:811D` |
| `$0480` | 2 | actor slot 0 type (= 1) | `81:ECE4` |
| `$0482-$048C` | 6×2 | actor types for slots 1-6, from record bytes `$06-$0B` | `81:ECFE`, `81:ECED-ED3E` |
| `$0490-$049E` | 8×2 | actor definition pointers (word `81:D3E9[2·type]`, bank `$81`) | `81:ED36`, `80:B13A` |
| `$04A0` | 4×2 | spawn group i (actor slot i+1): frames to the next attempt (`$3C + $1E·i` at set-up, `$3C` after a spawn) | `81:CB98`, `81:CC09-CC11`, `81:CC54` |
| `$04A8` | 4×2 | spawn group i: cost of one live actor of slot i+1 (record byte `$0C+2i`) | `81:CBA3`, `81:CC57`, `81:9C33` |
| `$04B0` | 4×2 | spawn group i: limit for wave + `$04C0` (record byte `$0D+2i`) | `81:CBAD`, `81:CC1F` |
| `$04B8-$04BE` | 4×2 | spawn wave phases, seeded from the field number, `+$44 +$36 +$54 +$90` a frame | `81:D27F-D294`, `81:D298-D2C2`, `81:D2C7` |
| `$04C0` | 2 | total cost of the live slot 1-4 actors: start cells add `$04A6[2·slot]` (= `$04A8` of that slot's group), spawns add and removals take off the cost (floor 0) | `80:B137`, `81:9A8F`, `81:CC5E`, `81:CCAA`, `81:9C22-9C3B` |
| `$04C2-$04C9` | 2×4 | exit door cell index, doors 0-3 | `80:A818`, `80:B0AB`, `80:B026` |
| `$04DC/$04DE` | 2+2 | frame counter / running sum of the ring `$04E0-$04FF`: the sum is the height the spawn place starts from | `81:CB71-CB89`, `81:CBD4-CBFA`, `81:CD56` |
| `$04E0-$04FF` | 16×2 | ring of `$0406 >> 4` (player Y), one sample every 4 frames | `81:CBD4-CBFA` |

docs/physics.md writes this range as `$04C2-$04C9` and docs/fields.md as
`$04C2-$04C8`; both are the same four words.

## Fishing line (`$0500-$0631`)

| Address | Size | Meaning | Evidence |
|---------|------|---------|----------|
| `$0500-$05FF` | 16×16 | line node array, `$0500 + $10·i`: node 0 the lure body, node 1 the line's end on the lure, nodes 2..n the corners, node n+1 the player's hand (n ≤ 14, so the hand reaches node 15 at `$05F0`). Per node `+0`/`+2` X, Y px; `+4`/`+6` last frame's X, Y; `+8` flags; `+$A` segment length to node i+1; `+$C`/`+$E` hook point (node 0) or corner pivot. The line reset clears only `$0500-$05EF`; removing the last corner reads node n+2 (`$0600-$0609` when n = 14) | `80:C83A-C846`, `80:C84B`, `80:CAB1`, `80:CA7B`, `80:CBC9-CBD5`, `80:C86A-C874`, `80:D9D1-D9E3`, `80:D87F-D891` |
| `$0508` | 2 | node 0's flags; its low byte is the lure angle in 4-steps (`0..$FC`) | `80:BF33`, `80:DA07-DC34` |
| `$050C/$050E` | 2+2 | node 0's hook point, set to lure + `80:BE33[d]` on a hook | `80:C3C9` |
| `$051A` | 2 | node 1's segment length; retraction takes its 8 px off this | `80:C0D7`, `80:C0FA-C165` |
| `$0600` | 2 | offset of the last corner node: `$10 × n` (`$10..$E0`; the insert refuses at `$E0`, so at most 13 corners, nodes 2..n) | `80:CBC9-CBD5`, `80:BF88`, `80:CA4D` |
| `$0602` | 2 | line length, px (sum of segment lengths) | `80:CAD5` |
| `$0604` | 2 | rest length, biased `$8000` | `80:BF7C`, `80:C5E7`, `80:C5EC` |
| `$0606` | 1 | reel input repeat state | `80:C54C-C586`, `80:C581` |
| `$0608` | 2 | line flags: 15 line out, 14 lure hooked, 13 lure flying, 12 A held, 11 line broke, 10 lure on a moving floor or conveyor (cleared at the start of every solve; nothing reads it), 9 line cut (both cuts also clear bits 13-14), 8 lure left the map, 7 line disabled, 2-0 cast direction then the lure's resting side (table in docs/physics.md §5) | `80:BF33`, `80:BF36`, `80:D396`, `80:D3C2`, `80:D6CC`, `80:CBB0-CBB9`, `80:DBC9-DBD2` |
| `$060A` | 2 | diagonal flight fraction | `80:C28A`, `80:C297` |
| `$060C` | 2 | hooked actor slot address (bit 15 = special object) | `80:C30E`, `80:C4FC` |
| `$060E` | 2 | pull scale when hooked to an actor: 0 at the cast, `$0800` while a hooked actor runs (its only writers) | `80:A39C`, `80:BF91`, `81:9D9F` |
| `$0610` | 2 | lure X offset from the hooked actor, clamped to its box | `80:C452-C4B0`, `80:C45B` |
| `$0612` | 2 | lure Y offset from the hooked actor, clamped to its box | `80:C452-C4B0`, `80:C45B` |
| `$0614` | 2 | caught-actor timer: `$0200` when a hooked actor reaches the player, counted down while it hangs from the rod, cleared when it is taken (score or a life); while non-zero it blocks casting, ladders and turning | `81:9BDA`, `81:9CC7`, `81:9D1C`, `80:97D9`, `80:A510`, `80:BF01` |
| `$0616` | 2 | rod angle (`0..$1E` even, `$20` = none) | `80:A57F-A5BD`, `80:A5BD` |
| `$0618` | 2 | rod tip pixel X (sprite) | `80:A631` |
| `$061A` | 2 | rod tip pixel Y (sprite) | `80:A672` |
| `$061C` | 2 | cast animation timer (1 at cast, counts to `$20`) | `80:BED5`, `80:C21A`, `80:BF9A` |
| `$061E` | 2 | frames the rest length changed in a row | `80:C5EF` |
| `$0620` | 2 | over-stretch accumulator (breaks at `$40`) | `80:C61B`, `80:C62E` |
| `$0622-$062C` | 2 each | free lure after the line breaks: X, Y (12.4), vX, vY, angle, spin | `80:C6FE`, `80:C76A`, `80:C73B-C760` |
| `$062E` | 2 | solver iteration budget: `$40` per solve, −1 per corner-finder re-walk and per corner push-out step; 0 aborts the line update (`80:C847` → `80:BE93`) | `80:C852-C855`, `80:D087-D08F`, `80:D804-D809`, `80:D956-D95B` |
| `$0630` | 2 | pad at the cast press; `$0631 & $0F` is the dpad nibble the cast direction is taken from | `80:BEB9`, `80:BEBC`, `80:BEF9` |

## Field gimmicks and objects (`$0660-$07DF`, `$0A00-$0B7F`)

| Address | Size | Meaning | Evidence |
|---------|------|---------|----------|
| `$0660` | 2 | object (gimmick) slot 0 type (= 0) | `81:ED09` |
| `$0662-$066E` | 7×2 | object (gimmick) types for slots 1-7, from record bytes `$14-$1A` | `81:ED1D` |
| `$0670-$067E` | 8×2 | object (gimmick) structure pointers, word `82:A75B[2·type]` (64 ids; 0 for id 0), bank `$82` | `81:ED4E`, `81:ED46`, `80:B065`, `82:8075` |
| `$0680-$06FB` | pool | object data: saved BG1 words of ids `$10/$11` (`$24` per slot), bridge blocks | `82:837D`, `82:90A2`, `82:931C` |
| `$06FC` | 2 | bytes used in `$0680` (max `$7C`) | `82:8065`, `82:8380-838B` |
| `$06FE` | 2 | bytes used in `$7E:5800` (max `$0800`) | `82:8068`, `82:8398-83A3` |
| `$0700-$07DF` | 7×`$20` | object workspace, slot t at `$0700 + $20·(t−1)` | `82:8058-8063`, `82:806D-808D`, `82:815D-8175` |
| `$0A00-$0B7F` | 12×`$20` | the second object list (`81:D980` objects; layout in docs/physics.md §1 "Other per-frame calls") | `81:D998`, `81:DA2E`, `81:DA04-DA2C` |

docs/physics.md calls `$0660-$066F` the field gimmick ids and
`$0670-$067F` the gimmick handler pointers (`81:ED1D`, `81:ED4E`);
docs/fields.md calls the same cells the object types and object structure
pointers (`81:ED1D`, `81:ED4E`). Both citations are the same code.

## Actors (`$0800+`)

| Address | Size | Meaning | Evidence |
|---------|------|---------|----------|
| `$026B` | 2 | number of live actors | `81:9A8C`, `81:CC83`, `81:9C18` |
| `$0800-$09F7` | `$2A`/slot | actor slots, 12 of them, `$2A` bytes apart. Per slot: words `+$00-$0A` copied to `$A0-$AA`; `+$0C`/`+$0E` position; `+$10`/`+$12` half-box; `+$18` state (non-zero → `81:9C3F`; `$FFFF` while the lure is hooked to it, `$78` on release); `+$1A` definition/handler pointer (bank `$81`); `+$28` used in the lure's distance test. A spawn's init sets `+$00` (bit 15 live, bit 0 = `+$04` ≥ `$0404`), `+$04/+$06` (X, Y) and `+$20` (1, 2 or `$10`); the appear effect keeps the init's `+$00` in `+$24` and the actor slot in `+$26` (docs/fields.md "Spawn inits") | `81:9AB9-9ABE`, `81:9AE2-9AEC`, `80:C446`, `80:C389`, `80:C452-C4B0`, `81:CCB4-CD0B`, `81:CE7A-CE9F`, `81:CDF4`, `81:CE05-CE07` |

## Time limit and HUD

| Address | Size | Meaning | Evidence |
|---------|------|---------|----------|
| `$026D` | 1 | frames to the next second (60) | `80:E989`, `80:E994` |
| `$026E` | 2 | time left, BCD (`$026F` minutes, `$026E` seconds), from record bytes `$1F`/`$20` | `80:E98C`, `80:E9E2`, `80:E97B-E98C` |
| `$0318-$031F` | 4×2 | HUD time cells in the `$0300` block: minutes, colon, tens, units (tile `$90 + digit`, colon `$9B`; attribute `$30`, `$34` at 0:30 or less) | `80:E9FF-EA5D`, `80:836F-837B` |

The digit words the NMI uploads are at `$0300` (above).

## HDMA tables and the water

| Address | Size | Meaning | Evidence |
|---------|------|---------|----------|
| `$0B80-$0B97` | | HDMA ch.6 table (`$212C` per line). Fixed head from `80:E5A3`: 64 lines `$13`, 16 `$17`, 32 `$13`, 8 `$17`, 24 `$13`, 8 `$17` (BG3 on for lines 64-79, 112-119, 144-151); from `$0B8C` the water routine appends `01 13 00` on odd frames, or `$13` / up to 8 lines of `$17` / `$13` around the water line on even frames | `80:E50D`, `80:E6B8`, `80:E5A3`, `80:E697-E6E3` |
| `$0B98-$0BAC` | 21 | HDMA ch.7 table (BG3 H/V scroll per line) | `80:E51C`, `80:E694`, `80:E5B6` |
| `$0BA8` | 2 | BG3 H scroll in that table, `$0210 − $0BB0` | `80:E684-E694` |
| `$0BAA` | 2 | BG3 V scroll in that table, `$5F − (water line)` | `80:E684-E694` |
| `$0BB0` | 2 | wave-row offset: `+$10` per wave-tile cycle, `+1` per frame on moving water | `81:ECD6`, `80:E753-E75A`, `80:E638`, `80:E691` |
| `$0BB2` | 2 | water height (field pixels); the V-IRQ line is `$0BB2 − $0212` | `81:ECC0`, `80:E629`, `80:E670` |
| `$0BB6` | 2 | water base height, from record byte `$1B` | `81:ECBD`, `80:E626`, `81:ECB6-ECD0` |
| `$0BB8` | 2 | water current: 1 every frame on moving water, else 0 | `81:ECD9`, `80:E632-E635`, `80:993B` |
| `$0BBA` | 2 | change of the water height this frame, px | `80:E62C-E62F`, `81:DB8B` |
| `$0BBC` | 2 | water surface Y, 10.6 + `$4000` (`(height << 6) + $4000`) | `81:ECCD`, `81:D3AC`, `80:E648` |
| `$0BBE` | 2 | water surface Y, one update older than `$0BBC` | `81:ECCD`, `80:E5EA-E5ED` |
| `$0BC2` | 2 | wave-tile accumulator (high byte = tile frame), `$FFFF` at set-up | `80:E70B`, `80:E732-E750` |
| `$0BC4` | 2 | its rate per frame (`$14` / `$20`); 0 in the ending | `80:E72C`, `80:86BA` |
| `$0BC6` | 2 | its wrap (`$0400` / `$0600`) | `80:E721` |
| `$0BC8` | 2 | splash cooldown (10) | `81:D3E5` |

**Odd frames and the HUD.** docs/gfx.md reads the odd-frame channel-6 table
(`$212C=$13` on all lines, `80:E64C`) as hiding BG3 — the HUD included.
docs/video-design.md §4 corrects that: only the wave row alternates, the
HUD windows come from the fixed head and are on every frame
(`80:E5A3`, verified against the logged `$0B80` tables). docs/gfx.md also
gives that fixed head as `$0B80-$0B8B` (12 bytes, `80:E50A`) while
docs/video-design.md §4 gives it as 19 bytes (`80:E50A-E514`); both list
the same six entries.

## Sound (`$1840-$1A07`)

| Address | Size | Meaning | Evidence |
|---------|------|---------|----------|
| `$1840-$19FF` | | sound driver work area (cleared by the upload) | `9D:801A` |
| `$1840-$18FF` | | the other sound context (swapped with `$1940-$19FF`) | `9D:8217` |
| `$1860` | 2 | song context sample load address (end of the effect samples) | `9D:80CD`, `9D:81EE` |
| `$1900` | 2 | sound command (0 = none) | `9D:80F1` |
| `$1902` | 2 | sound command parameter | `80:8158`, `9D:8150` |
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
| `$1A00` | 2 | current song (low 6 bits), bit 15 = set (clear: the next `80:8907` skips the fade), bit 14 picks command-4 parameter 10 (mono) | `80:890D`, `80:8910-8913`, `80:EDBF`, `80:8942`, `80:EFC1` |
| `$1A04` | 2 | priority of the last effect request taken; nothing lowers it when the effect ends, but once `$2143` bit 0 is clear and nothing is pending the next request is taken whatever its priority and replaces it | `80:899D`, `80:80BF`, `80:8982-8996` |
| `$1A06` | 2 | sound request: bit 15 = pending, low byte indexes `80:89C9` | `80:8142`, `80:89A4`, `80:814A` |

Nothing outside bank `$9D` reads `$1840-$19FF`; a search of the listing for
every `$18xx`/`$19xx` operand finds only the callers' writes to `$1900` and
`$1902` (docs/audio-port.md, "WRAM the replaced routines write"). Reset
clears `$1A00`, `$1A04` and `$1A06` (`80:80BC-80C5`).

## Bank `$7E` (above the low-RAM mirror) and `$7F`

| Address | Size | Meaning | Evidence |
|---------|------|---------|----------|
| `$7E:2000-3FFF` | 4096×2 | BG1 tilemap, 64×64 words | `80:AEBE`, `80:AFCD`, `80:B21A` |
| `$7E:4000-40FF` | | map rows −4..−1 (edge copies); `81:8800` reads them with Y + `$20`; the segment trace reads only row −1 (`$7E:40C0`) for every negative row | `80:B15B`, `80:B172`, `81:8835`, `80:E293-E29C`, `80:E2F5-E2FE` |
| `$7E:4100-50FF` | 64/row | field map cells (shape << 3 \| kind), 64×64; also written in play by the field objects and by the `81:DD6D` creatures (marker bytes 4-6 or 0, in shape-0 cells only) | `80:AFB0`, `81:88C6`, `80:AFAD`, `80:B03A`, `81:E109-E12F` |
| `$7E:5100-51FF` | | map rows 64..67 (edge copies); the segment trace reads row 64 (`$7E:5100`) for rows 64..575 | `80:B15B`, `80:B195`, `80:E284-E291`, `80:E2E6-E2F3` |
| `$7E:5200-53FF` | 2/colour | CGRAM shadow; the NMI's CGRAM DMA source is `$7E:5200 + 2×$0238` | `80:838B`, `80:8A8B` |
| `$7E:52E2-52E8` | | colours `$71-$74`, rotated one step by the conveyor colour cycling | `82:85EE`, `82:862E` |
| `$7E:5300-53FF` | | OBJ palette 0 (colours `$80-$8F`) from `81:EC52`; cleared at field set-up | `81:EC91-EC9A`, `81:EC81` |
| `$7E:5400` | 2 | field tile count | `80:AFBA` |
| `$7E:5402-5501` | 256 | tile selection mask, one byte per 8-tile chunk | `80:AF3C` |
| `$7E:5460-546F` | 8×2 | copy of the actor types | `81:ED5E` |
| `$7E:5470-547F` | 8×2 | copy of the object types, bit 15 = present | `81:ED74` |
| `$7E:5502-5507` | 6 | palette selectors (then tile chunk buffer `$5502-$5601`) | `80:AEEE`, `80:AF5F` |
| `$7E:5600-57DF` | | 15 theme palettes | `80:AEFC` |
| `$7E:5608` | 2 | (replay menu) what the save-RAM list shows: bit 15 (toggled by row 1 of that list) the field number instead of each entry's size, applied while bit 14 is set; bit 14 set when the save-RAM list is drawn, cleared when the BUFFER list is; 0 at each visit | `82:AC7B`, `82:B7DB-B7E2`, `82:B70D-B714`, `82:B801-B808`, `82:B75D-B76A`, `82:B793-B7AA` |
| `$7E:5800+` | pool | object ids `$10/$11`, per run: `+0` first cell, `+2` ±`$12`, `+4` phase, `+6` tile words per pair (`$06FE` bytes used) | `82:90D2-90E9`, `82:917C-9209` |
| `$7E:6000-617F` | `$60`×4 | source of the `$0226` transfers for the request `$7FFF`: the squashed player's tiles, drawn by the crushed death's `80:ACAE` (with DB = `$7E`: 3 × 4 tiles, the frame at `$8F:8000 + $4680` sampled into the bottom rows, docs/physics.md §3 "Crushed"); cleared by the exit-door sequence | `80:81EC-8247`, `80:AC5E`, `80:ACB7-ACBC`, `80:ACAE-AE7F`, `80:A8C8-A8DD` |
| `$7E:8000-AFFF` | | actor and object sprite lists: word `[2c]` = offset of entry c's frame list (8 bytes a frame), then the frame lists and pieces; built at field set-up only | `81:ED87`, `81:EE41`, `81:F0A0-F1FE`, `81:E7F3-E809` |
| `$7E:C000-CBFF` | 32×96 | the credits' glyph buffer: OBJ tile t at + 32·t, sent to VRAM word 16·t when loaded | `82:CFE8-CFF4`, `82:D31C-D34A`, `82:D3B3-D3FA`, `82:D0E3-D10B` |
| `$7E:CC00-CDFF` | 64×8 | the credits' slot cache: per line (number AND 7) and character position, the slot used last | `82:CFF6-D002`, `82:D29E-D2A6`, `82:D2EE-D2F0`, `82:D327` |

`$7F` is cleared at reset (`80:8040-806D`); that clear, `STA $7F0000,X` at
`80:8067`, is the only long store to it, no block move targets it and no
`PLB` can load `$7F` (docs/physics.md §4 "Pixel queries"; a bank-`$7E`
indexed store carrying into `$7F` is only partly ruled out). Its only reader is a bank carry: the body-box test `81:89C0` with
the box top above pixel 0 reads `$7F:4000-413F` instead of the border rows
at `$7E:4000`, and finds 0 there (docs/physics.md §4, "Pixel
queries").

The game's 2 KB battery RAM is not WRAM: it is `$70:0000-07FF`
(docs/disasm.md "Attract demo selection", docs/port-design.md "Save RAM").
