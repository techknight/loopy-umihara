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
| `$0080-$0082` | 3 | decompressor source pointer; also the 24-bit demo-input pointer during playback | `80:8F39-8F3D`, `80:8AEB-8B31` |
| `$0080` | 2 | floor movement: acceleration toward the conveyor speed (8, or 1 when slippery) | `80:98E9-9B66` |
| `$0082` | 2 | floor movement: animation speed, `|x − $8000| · 3 / 2` | `80:98E9-9B66` |
| `$0083-$0085` | 3 | decompressor callback address | `80:8F8F`, `80:AF9E` |
| `$0084` | 2 | floor movement: base (conveyor) speed `$0450[2k]`, 10.6 | `80:98E9-9B66`, `80:9928-9947` |
| `$0086` | 2 | decompressor: bytes until the callback | `80:8F84`, `80:AFAB` |
| `$0086` | 2 | floor movement: walk step (`$10`, or 4 when slippery, 0 when walking is disabled) | `80:98E9-9B66`, `80:99C8-99F9` |
| `$0088/$0089` | 1+1 | decompressor flag byte / flags left | `80:8F5B-8F5F` |
| `$008A` | 2 | decompressor copy count | `80:8FC8`, `80:900D` |
| `$008C` | 1 | decompressor copy control byte | `80:8F9E` |
| `$0090` | 2 | decompressor output offset in `$7E` | `80:8F41`, callbacks |
| `$0090` | 2 | object pointer (= `$0400` for the player) for `81:D3A8` and friends | `80:9794-97AC` |
| `$0092` | 2 | decompressor history ring index | `80:8F82`, `80:8FF3` |
| `$0094` | 2 | tile upload VRAM word address | `80:AF33`, `80:AF52` |
| `$0096` | 2 | tile chunk index across both theme streams | `80:AF35`, `80:AF3A` |
| `$0096` | 2 | line update: saved S for the abort path `80:BE93` | `80:BEA2`, `80:BE93` |
| `$00A0-$00AA` | 2 each | object work copy: `$A0` flags, `$A2` foot offset, `$A4`/`$A6` X/Y, `$A8`/`$AA` velocity. Used by the player (copy of `$0400-$040A`) and by each actor slot (copy of its `+$00-$0A`) | `80:9794-97AC`, `80:9E29-9E41`, `81:9AC3` |
| `$00C0-$00CF` | 16 | decompressor history ring | `80:8F45`, `80:8F79` |
| `$00CA` | 2 | `81:8B82` result flags: 15 floor (bits 8-10 = that cell's kind), 14 ceiling, 13/12 wall left/right, 7/6 slope, 0 could not be placed | `81:8B82` |
| `$00F8/$00F9` | 2 | player's copy of `$0240` at entry; zeroed while knockback runs | `80:9748-9750`, `80:9761` |
| `$00FA` | 2 | player's copy of `$0244` (new presses) at entry | `80:9748-9750` |
| `$00FE` | 2 | bit 15 set by `80:94C7` this frame: skip walking | `80:94C7` |
| `$00FF` | 2 | bit 7 set by the ladder/door entry `80:94C7` | `80:94C7` |

Direct page is 0 everywhere except `80:BD28-BD69`, which runs with
`D = $1000 + ($021E >> 10)` and clears an object record through it
(`80:BD27-BD69`, `tools/recomp65816.py`).

`$0034` is read by the ledge-climb frame index and by the knockback sprite
attribute (`80:9DEB[(($34 >> 3) & $FF) mod 6]`, `80:9521-96A7`), but no
document says what it holds, so it has no row.

## Kernel, NMI and IRQ

| Address | Size | Meaning | Evidence |
|---------|------|---------|----------|
| `$0200` | 1 | frame counter, `INC` every NMI | `80:81BE`; kernel waits on it `80:80EA` |
| `$0201` | 1 | NMI upload control: bit 7 = do uploads, bit 6 = re-arm only, bit 4 = extra `$0300` transfers (the HUD digits, 32 bytes a frame); cleared at reset | `80:81C1`, `80:819D`, `80:8343`, `80:80C9-80DC` |
| `$0208` | 8 | warm-boot signature (copy of `80:845C`) | `80:8029`, `80:8074` |
| `$0BC0` | 1 | value the IRQ writes to `$2100`: `$0A` on odd play frames, 8 on even ones; `$0F` on the replay/attract menu | `80:8457`, `80:8453-8456`, `80:E655`, `80:E66D`; docs/gfx.md, docs/video-design.md §7 |
| `$1E38-$1F37` | 64×4 | task stacks | `80:808D` |
| `$1E3D` | 2 | task 0's RTL address, replaced by reset with `$84DE` so task 0 starts at `80:84DF` | `80:808D-80B3` |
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
| `$0202` | 2 | state flags: bit 15 stops the title timeout, bit 14 = exit taken (open). Bit 15 also ends the field's frame loop (exit, death, demo end); bit 10 set on death and on entering the exit door; bit 9 = camera look mode (open: who sets it); bit 8 freezes `$0240`; bit 0 toggled every play frame by the water routine | `80:EC3D`, `80:858C`, `80:877B-87DB`, `80:91AB`, `80:A7EA`, `80:B264-B31D`, `80:8B34`, `80:E65C` |
| `$0204` | 2 | flags: `$8000` at play start, bit 10 set on the short-time path, bit 0 cleared per pass (open). Bit 9 = a demo is running (Start ends it); bit 8 = demo playback; the attract selection sets `$8300` with bit 0 from bit 12 of its result | `80:852D`, `80:854B`, `80:8557`, `80:EA95`, `80:8B34`, `80:88B2` |
| `$0250` | 2 | title frame count; and the field loop's frame counter, `INC` per play frame (the moving-water routine takes its sine phase from it) | `80:EC2E`, `80:8792`, `80:9868`, `80:E603-E64B` |
| `$0252` | 2 | `$0708` or `$012C` at play start, `-$14` per pass, floor 0 (open). Read by the continue rule with record byte 4 | `80:853C`, `80:859A`, `80:85E4-8613` |
| `$0254/$0255` | | set at the top level's entry (open: meaning not read) | `80:84DF-84F4` |
| `$0257` | | 0 at play start (open: meaning not read) | `80:8522-854E` |
| `$0259` | | `$1000` at play start (open: meaning not read) | `80:8522-854E` |
| `$025A` | 1 | BCD count, `-1` per pass; borrow ends play (open). docs/audio.md calls it the play counter: on the borrow `80:85BB` reaches the game-over screen `82:DC3A` | `80:85AB`, `80:85BB` |
| `$025B` | 1 | current field number; set from the title's result, from the attract-demo selection and from the exit taken | `80:8511`, `80:9086`, `80:84FC`, `80:88B2`, `80:85DC` |
| `$0270` | 2 | title result (`$FFFF` on timeout) | `80:EC4A` |
| `$0272` | 2 | title timeout, 1500 frames. Also counted down by the ending (240 frames of the water routine) and read as the divisor bound `min($0272 + 3, 255)` in the attract-demo selection, which clears it to 0 only when save RAM is **not** valid (`82:C1E5` returns carry *clear* when it is valid — `82:C2B5` `CLC` against `82:C2B8` `SEC` — so the `BCC` at `82:AAA0` skips the `STZ $0272`) | `80:EC07`, `80:EC42`, `80:8618-86F9`, `80:8656`, `82:AAA0-AACE`, `82:C2B1-C2B9` |
| `$0274` | 2 | title: result gets bit 15 when 100 (open) | `80:EC54` |

## Random numbers

| Address | Size | Meaning | Evidence |
|---------|------|---------|----------|
| `$023E` | 2 | random number state (16-bit; the title loop draws once a frame, the attract selection once) | `81:D363`, `81:D378`, `80:EC37`, `82:AAAE-AACE` |

## Demo playback and recording

| Address | Size | Meaning | Evidence |
|---------|------|---------|----------|
| `$0262` | 2 | demo input pointer (16-bit part); ≥ 0 selects recording when playback is off | `82:AAE6`, `80:8B49` |
| `$0264` | 1 | demo input bank | `82:AAE0` |
| `$0265` | 1 | demo input count (set 1 at start); at 0 the pointer advances by 2 and the next record is read, word `$00FF` ends the demo | `82:AAEC`, `80:8AF5`, `80:8AEB-8B31` |
| `$7E:AFFC` | 2 | demo-recording ring pointer; 0 at boot (`82:C3BD`). Ring management open | `80:8B49-8BBD`, `82:C3C2` |
| `$7E:AFFE` | 2 | demo-recording ring pointer; 0 at boot (`82:C3BD`). Ring management open | `80:8B49-8BBD`, `82:C3C2` |
| `$7E:B000` | 2 | `$FFFF` at boot (`82:C3BD`); base of the recording ring of 2-byte records indexed `& $07FE` | `82:C3C2`, `80:8B49-8BBD` |
| `$7E:B002` | 2 | `$FFFF` at boot | `82:C3C2` |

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

When the scroll crosses an 8-px row `80:B3D8-B427` queues a two-row tilemap
upload from `$7E:2000` (`80:8AA4`).

## NMI upload queues and PPU shadows

| Address | Size | Meaning | Evidence |
|---------|------|---------|----------|
| `$021C` | 1 | HDMA enable shadow → `$420C`: `$E0` in play, `$20` on the title and at play end, 0 at reset | `80:83D2`, `80:E564`, `80:EBE1`, `80:86A3`, `80:80C9-80DC` |
| `$021E` | 2 | line dot sprites used this frame | `80:B611`, `80:BCB7` |
| `$0220` | 2 | OAM DMA size and extra-transfer bound (544 bytes for OAM; `$10`-byte transfers from `$00:1000` stepped from VRAM word `$0040`) | `80:81DC`, `80:82E0`, `80:82E0-833D` |
| `$0222` | 2 | follow-on value for `$0220` | `80:832D` |
| `$0226` | 2 | VRAM block upload request (bit 15 = done): 4×`$60` bytes to VRAM `$0010/$0110/$0210/$0310`, source `$7E:6000` when the value is `$FFFF`, else `$8F:v`. Requested by the player sprite builder | `80:81EC-8247`, `80:A4E1` |
| `$0228` | 2 | VRAM block upload request (bit 15 = done): 2×`$40` bytes to `$0400/$0500` from `$99:(v+$5049)`. Requested by the player sprite builder. `$0229` is its flag byte | `80:824A-827D`, `80:A4E1`; docs/port-design.md |
| `$022A` | 2 | VRAM block upload request (bit 15 = done): 2×`$40` bytes to `$0420/$0520` from `$9B:(v+$59AF)`. `$022B` is its flag byte | `80:8280-82B3`; docs/port-design.md |
| `$022C` | 2 | VRAM block upload request (bit 15 = done): `$20` bytes to `$0100` from `$9B:(v+$59AF)` | `80:82B6-82DD` |
| `$022E` | 2 | first BG1 field tile (`$03F2 − count`) | `80:AFBE`, `80:AF2C` |
| `$0230` | 2 | top of actor tiles (must be < `$022E`) | `81:EDCD`, `80:873D` |
| `$0236` | 2 | OAM address → `$2102`: `($027E & $1FC) >> 1`, so the frontmost sprite is entry `$027E / 4`; 0 at the start of the OAM build | `80:83C7`, `80:9066-906D`, `80:9036` |
| `$0238` | 2 | CGRAM upload: first colour (bit 15 = done) | `80:8380`, `80:837E`, `82:862E` |
| `$023A` | 2 | CGRAM upload: colour count | `80:839C` |
| `$027C` | 2 | OAM builder low bound, `$60` at the start of the build | `80:9036` |
| `$027E` | 2 | OAM builder high bound, `$200` at the start of the build | `80:9036` |
| `$0280-$02F1` | 7/entry | VRAM transfer queue (size, VRAM addr, 24-bit src; size 0 ends) | `80:83EC` |
| `$02F2` | 2 | VRAM queue write pointer (reset to `$0280`) | `80:842D`, `80:83EC` |
| `$0300` | 32 | HUD digit words uploaded when `$0201` bit 4 is set: 6 words to BG3 map word `$05A7` (score), 4 to `$05B8` (time), 6 to `$05F6` (high score) | `80:8340-837B`; docs/video-design.md §4 |
| `$1000` | | source of the `$0220`/`$0222` OBJ character transfers (the fishing line's graphics), planes 0-1 only, up to 512 bytes a frame | `80:82E0-833D`; docs/video-design.md §5 |
| `$1BE0` | 544 | OAM shadow, DMA'd to `$2104` every frame. Entries 0-23 are fixed users: the lure at `$1BE0`/`$1BE4`, then the line dots, then the player at 16-23; `80:905C` clears the slot table `$1BE0,X` | `80:81D3`, `80:81C6-81E4`, `80:B61C`, `80:905C` |

docs/disasm.md lists the writers of `$0201` bits 7/6/4, of `$0226-$022C`
and of `$0238`/`$023A` as open; docs/physics.md §7 names `80:A4E1` as the
requester of `$0226` and `$0228`.

**`$0220`.** docs/port-design.md ("Attract loop, 16000 frames") calls
`$0220` the VRAM queue count. The row above keeps the reading established
from code (`80:81DC`, `80:82E0`); both citations are recorded here rather
than one being chosen.

## Player (`$0400-$043F`)

| Address | Size | Meaning | Evidence |
|---------|------|---------|----------|
| `$0400` | 2 | player state flags: 15 active, 0 facing left (bit 0 also set from the start cell), 1 on floor, 2 walking, 4 ladder top pose, 5 ladder column parity, 6/7 slope under the feet, 8-10 kind of the floor cell, 11 on a ladder, 12 climbing a ledge (table in docs/physics.md §3) | `80:90B9`, `80:9E2D`, `80:B0E1-B0E9`, `80:90B3` |
| `$0402` | 2 | foot offset for collision (10.6), set by `81:8B82` on slopes | `81:8FB6`, `81:8FDE`, `80:941E` |
| `$0404` | 2 | X, unsigned 10.6 (start position from the start cell via `82:8000`) | `80:9E35`, `80:9E43`, `80:B0FE` |
| `$0406` | 2 | Y, 10.6 + `$4000` (start position from the start cell) | `80:9E39`, `80:9E4F`, `80:B103` |
| `$0408` | 2 | X velocity, signed 10.6 per frame | `80:9B7F`, `80:9E3D` |
| `$040A` | 2 | Y velocity, signed 10.6 per frame (+ = down) | `80:9830`, `80:9E41` |
| `$040C` | 2 | pixel X = `$0404 >> 6` | `80:9E4C` |
| `$040E` | 2 | pixel Y = `($0406 >> 6) − $100` | `80:9E5C` |
| `$0410` | 2 | 6 at field start (open: box half-sizes?) | `80:90D1` |
| `$0412` | 2 | 10 at field start (open: box half-sizes?) | `80:90D1` |
| `$0420` | 2 | animation frame (even; index into the sprite tables `80:9F3F`, `80:9FD9`, `80:A073`, `80:A10D`, `80:A1A7`, `80:A241`, `80:A2DB`) | `80:A616-A6B7`, `80:98E3` |
| `$0424` | 2 | walk animation phase, `+= $82` per frame, wraps at `$0C00` | `80:9B23`, `80:9B31` |
| `$0426` | 2 | crouch / landing counter | `80:98E9`, `80:98CF`, `80:98D8` |
| `$0428` | 2 | air speed limit, `$20..$60` (from ground speed) | `80:9ACD`, `80:9888`, `80:9ADD` |
| `$042A` | 2 | accumulated upward line pull while crouched | `80:9C30`, `80:9C4A` |
| `$042C` | 2 | this frame's line pull, X, signed 10.6 | `80:A43E` |
| `$042E` | 2 | this frame's line pull, Y, signed 10.6 | `80:A43E` |
| `$0430` | 2 | copy of Y velocity at entry | `80:97A4` |
| `$0432` | 2 | lure-rod frame index (sprite) | `80:A603` |
| `$0434` | 2 | knockback: low byte = frames, high byte = kind | `80:9752-9788`, `80:9767` |
| `$0436` | 2 | ledge-climb / ladder counter | `80:95FE-9616`, `80:9DB6`, `80:9613` |
| `$0438` | 2 | invulnerability frames, `DEC` per frame | `80:978A`, `80:978F` |
| `$043A` | 2 | exit-door sequence (low byte counts, high byte = exit index `$043B`) | `80:A82B`, `80:A84B` |
| `$043B` | 1 | low 2 bits pick the exit (field bytes `$21-$24`); the door's index in the 4-entry list `$04C2` | `80:85CB`, `80:A7EA` |
| `$043C` | 2 | death sequence timer (high byte picks the path) | `80:AA00`, `80:91CD` |
| `$043E` | 1 | death sub-state / exit bits | `80:AA3B`, `80:AAFD` |
| `$043F` | 1 | walk-release timer (8) | `80:99C8-99F9`, `80:99F6` |

`$0410`/`$0412` and the player's sprite-attribute cell `$20,X` are listed
as open in docs/physics.md ("writers not found").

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
| `$04A0/$04A8/$04B0` | 4×2 each | from record bytes `$0C-$13`, per spawn group i: `$04A8[2i]` = first byte, `$04B0[2i]` = second, `$04A0[2i]` = `$3C + $1E·i` (meaning open) | `81:CB98-CBAD`, `81:CB8B-CBBC` |
| `$04C0` | 2 | sum of `$04A6[2·slot]` over spawn cells (open) | `80:B137` |
| `$04C2-$04C9` | 2×4 | exit door cell index, doors 0-3 | `80:A818`, `80:B0AB`, `80:B026` |

docs/physics.md writes this range as `$04C2-$04C9` and docs/fields.md as
`$04C2-$04C8`; both are the same four words.

## Fishing line (`$0500-$0631`)

| Address | Size | Meaning | Evidence |
|---------|------|---------|----------|
| `$0500-$05EF` | 16×15 | line node array, `$0500 + $10·i`: node 0 the lure body, node 1 the line's end on the lure, nodes 2..n the corners, node n+1 the player's hand. Per node `+0`/`+2` X, Y px; `+4`/`+6` last frame's X, Y; `+8` flags; `+$A` segment length to node i+1; `+$C`/`+$E` hook point (node 0) or corner pivot | `80:C83A`, `80:C84B`, `80:CAB1`, `80:CA7B` |
| `$0508` | 2 | node 0's flags; its low byte is the lure angle in 4-steps (`0..$FC`) | `80:BF33`, `80:DA07-DC34` |
| `$050C/$050E` | 2+2 | node 0's hook point, set to lure + `80:BE33[d]` on a hook | `80:C3C9` |
| `$051A` | 2 | node 1's segment length; retraction takes its 8 px off this | `80:C0D7`, `80:C0FA-C165` |
| `$0600` | 2 | offset of the last corner node: `$10 × n` (`$10..$E0`, so at most 14 corners) | `80:CBC9`, `80:BF88`, `80:CA4D` |
| `$0602` | 2 | line length, px (sum of segment lengths) | `80:CAD5` |
| `$0604` | 2 | rest length, biased `$8000` | `80:BF7C`, `80:C5E7`, `80:C5EC` |
| `$0606` | 1 | reel input repeat state | `80:C54C-C586`, `80:C581` |
| `$0608` | 2 | line flags: 15 line out, 14 lure hooked, 13 lure flying, 12 A held, 11 line broke, 10 lure on a moving floor, 9 line cut, 8 lure left the map, 7 line disabled, 2-0 cast direction then the lure's resting side (table in docs/physics.md §5) | `80:BF33`, `80:BF36` |
| `$060A` | 2 | diagonal flight fraction | `80:C28A`, `80:C297` |
| `$060C` | 2 | hooked actor slot address (bit 15 = special object) | `80:C30E`, `80:C4FC` |
| `$060E` | 2 | pull scale when hooked to an actor (open: written by actors) | `80:A39C` |
| `$0610` | 2 | lure X offset from the hooked actor, clamped to its box | `80:C452-C4B0`, `80:C45B` |
| `$0612` | 2 | lure Y offset from the hooked actor, clamped to its box | `80:C452-C4B0`, `80:C45B` |
| `$0614` | 2 | (open) line-pose timer; blocks casting, ladders, turning | `80:97D9`, `80:A510`, `80:BF01` |
| `$0616` | 2 | rod angle (`0..$1E` even, `$20` = none) | `80:A57F-A5BD`, `80:A5BD` |
| `$0618` | 2 | rod tip pixel X (sprite) | `80:A631` |
| `$061A` | 2 | rod tip pixel Y (sprite) | `80:A672` |
| `$061C` | 2 | cast animation timer (1 at cast, counts to `$20`) | `80:BED5`, `80:C21A`, `80:BF9A` |
| `$061E` | 2 | frames the rest length changed in a row | `80:C5EF` |
| `$0620` | 2 | over-stretch accumulator (breaks at `$40`) | `80:C61B`, `80:C62E` |
| `$0622-$062C` | 2 each | free lure after the line breaks: X, Y (12.4), vX, vY, angle, spin | `80:C6FE`, `80:C76A`, `80:C73B-C760` |
| `$062E` | 2 | solver iteration budget (`$40`) | `80:C852`, `80:C855` |
| `$0630` | 2 | pad at the cast press; `$0631 & $0F` is the dpad nibble the cast direction is taken from | `80:BEB9`, `80:BEBC`, `80:BEF9` |

## Field gimmicks and objects (`$0660-$067F`)

| Address | Size | Meaning | Evidence |
|---------|------|---------|----------|
| `$0660` | 2 | object (gimmick) slot 0 type (= 0) | `81:ED09` |
| `$0662-$066E` | 7×2 | object (gimmick) types for slots 1-7, from record bytes `$14-$1A` | `81:ED1D` |
| `$0670-$067E` | 8×2 | object (gimmick) structure/handler pointers, word `82:A75B[2·type]`, bank `$82` | `81:ED4E`, `80:B065`, `82:8075` |

docs/physics.md calls `$0660-$066F` the field gimmick ids and
`$0670-$067F` the gimmick handler pointers (`81:ED1D`, `81:ED4E`);
docs/fields.md calls the same cells the object types and object structure
pointers (`81:ED1D`, `81:ED4E`). Both citations are the same code.

## Actors (`$0800+`)

| Address | Size | Meaning | Evidence |
|---------|------|---------|----------|
| `$0800+` | `$2A`/slot | actor slots, 12 of them, `$2A` bytes apart. Per slot: words `+$00-$0A` copied to `$A0-$AA`; `+$0C`/`+$0E` position; `+$10`/`+$12` half-box; `+$18` state (non-zero → `81:9C3F`; `$FFFF` while the lure is hooked to it, `$78` on release); `+$1A` definition/handler pointer (bank `$81`); `+$28` used in the lure's distance test | `81:9AB9-9ABE`, `81:9AE2-9AEC`, `80:C446`, `80:C389`, `80:C452-C4B0` |

## Time limit and HUD

| Address | Size | Meaning | Evidence |
|---------|------|---------|----------|
| `$026D` | 1 | frames to the next second (60) | `80:E989`, `80:E994` |
| `$026E` | 2 | time left, BCD (`$026F` minutes, `$026E` seconds), from record bytes `$1F`/`$20` | `80:E98C`, `80:E9E2`, `80:E97B-E98C` |

The digit words the NMI uploads are at `$0300` (above).

## HDMA tables and the water

| Address | Size | Meaning | Evidence |
|---------|------|---------|----------|
| `$0B80-$0B97` | | HDMA ch.6 table (`$212C` per line). Fixed head from `80:E5A3`: 64 lines `$13`, 16 `$17`, 32 `$13`, 8 `$17`, 24 `$13`, 8 `$17` (BG3 on for lines 64-79, 112-119, 144-151); from `$0B8C` the water routine appends `01 13 00` on odd frames, or `$13` / up to 8 lines of `$17` / `$13` around the water line on even frames | `80:E50D`, `80:E6B8`, `80:E5A3`, `80:E697-E6E3` |
| `$0B98-$0BAC` | 21 | HDMA ch.7 table (BG3 H/V scroll per line) | `80:E51C`, `80:E694`, `80:E5B6` |
| `$0BA8` | 2 | BG3 H scroll in that table, `$0210 − $0BB0` | `80:E684-E694` |
| `$0BAA` | 2 | BG3 V scroll in that table, `$5F − (water line)` | `80:E684-E694` |
| `$0BB0` | 2 | water phase / offset | `81:ECD6`, `80:E638` |
| `$0BB2` | 2 | water height (field pixels); the V-IRQ line is `$0BB2 − $0212` | `81:ECC0`, `80:E629`, `80:E670` |
| `$0BB6` | 2 | water base height, from record byte `$1B` | `81:ECBD`, `80:E626`, `81:ECB6-ECD0` |
| `$0BB8` | 2 | water current | `80:993B` |
| `$0BBA` | 2 | written by the moving-water routine (open: meaning not read) | `80:E603-E64B` |
| `$0BBC` | 2 | water surface Y, 10.6 + `$4000` (`(height << 6) + $4000`) | `81:ECCD`, `81:D3AC`, `80:E648` |
| `$0BBE` | 2 | water surface Y, second copy | `81:ECCD`, `80:E648` |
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
| `$1A00` | 2 | current song (low 6 bits), bit 15 = set, bit 14 picks command-4 parameter 10 (mono) | `80:890D`, `80:EDBF`, `80:8942`, `80:EFC1` |
| `$1A04` | 2 | priority of the pending/last effect request (never lowered) | `80:899D` |
| `$1A06` | 2 | sound request: bit 15 = pending, low byte indexes `80:89C9` | `80:8142`, `80:89A4`, `80:814A` |

Nothing outside bank `$9D` reads `$1840-$19FF`; a search of the listing for
every `$18xx`/`$19xx` operand finds only the callers' writes to `$1900` and
`$1902` (docs/audio-port.md, "WRAM the replaced routines write"). Reset
clears `$1A00`, `$1A04` and `$1A06` (`80:80BC-80C5`).

## Bank `$7E` (above the low-RAM mirror) and `$7F`

| Address | Size | Meaning | Evidence |
|---------|------|---------|----------|
| `$7E:2000-3FFF` | 4096×2 | BG1 tilemap, 64×64 words | `80:AEBE`, `80:AFCD`, `80:B21A` |
| `$7E:4000-40FF` | | map/border rows above row 0 | `81:8835`, `80:B172` |
| `$7E:4100-50FF` | 64/row | field map cells (shape << 3 \| kind), 64×64 | `80:AFB0`, `81:88C6`, `80:AFAD`, `80:B03A` |
| `$7E:5100-51FF` | | border rows below row 63 | `80:B195` |
| `$7E:5200-53FF` | 2/colour | CGRAM shadow; the NMI's CGRAM DMA source is `$7E:5200 + 2×$0238` | `80:838B`, `80:8A8B` |
| `$7E:52E2-52E8` | | colours `$71-$74`, rotated one step by the conveyor colour cycling | `82:85EE`, `82:862E` |
| `$7E:5300-53FF` | | OBJ palette 0 (colours `$80-$8F`) from `81:EC52`; cleared at field set-up | `81:EC91-EC9A`, `81:EC81` |
| `$7E:5400` | 2 | field tile count | `80:AFBA` |
| `$7E:5402-5501` | 256 | tile selection mask, one byte per 8-tile chunk | `80:AF3C` |
| `$7E:5460-546F` | 8×2 | copy of the actor types | `81:ED5E` |
| `$7E:5470-547F` | 8×2 | copy of the object types, bit 15 = present | `81:ED74` |
| `$7E:5502-5507` | 6 | palette selectors (then tile chunk buffer `$5502-$5601`) | `80:AEEE`, `80:AF5F` |
| `$7E:5600-57DF` | | 15 theme palettes | `80:AEFC` |
| `$7E:6000` | `$60`×4 | source of the `$0226` transfers when the request word is `$FFFF` | `80:81EC-8247` |

`$7F` is cleared at reset (`80:8040-806D`); no document establishes a use
for it.

The game's 2 KB battery RAM is not WRAM: it is `$70:0000-07FF`
(docs/disasm.md "Attract demo selection", docs/port-design.md "Save RAM").
