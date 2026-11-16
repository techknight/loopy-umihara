# Fields (levels)

Addresses are SNES `BB:AAAA` from `build/gfx.lst`. Graphics formats (the
decompressor, tiles, palettes, BG layers) are in `docs/gfx.md`. **Verified**
marks results checked against Mesen 2 with the named script; everything else
is read from the code or data. `tools/um_fields.py` implements this
document and writes renders and a report (`../screenshots/fields/`).

## Records (81:F218)

`80:9084` / `80:9089`: byte X of the record of field A (default `$025B`);
`80:9071`: X += record address, for loops that index `$81:0000,X`
(`81:ECF0`, `81:ED0F`, `81:CB8E`, `80:AF8E`). The record address is word
`81:F218[2·field]` in bank `$81` (`80:907E`, `80:9093`).

64 pointers, 49 distinct 37-byte records (`81:F298-F9AC`). Ids `$11 $13 $15
$17-$1B $1D-$23` point at record 0 (`81:F298`).

| Offset | Size | Meaning | Code |
|--------|------|---------|------|
| `$00` | 3 | 24-bit pointer to the compressed field stream (cell map, tilemap, tile mask, palette selectors) | `80:AF92-AF9C` |
| `$03` | 1 | theme (& 7): tile/palette streams `80:AE80`, BG2 picture `80:E45B`, water table `80:E6E8`, `80:A87E` table `80:A9F0` | `80:AFD8`, `80:E3E9`, `80:E711`, `80:E760`, `80:A87E` |
| `$04` | 1 | field number shown to the player, different in every record (0-57; 9, 13, 19, 27, 32, 39, 44, 53 and 54 are not used). `82:C7E3` writes the five BG3 glyphs at `82:C7A1` (tiles `$8D $9D $8B $8E $8F`) to BG3 map word `$05CD` and this byte in decimal from `$05D3` (digit tiles `$90-$99`, `82:C7BD`; the tens digit is left out when it is 0, `82:C7F4-C837`). `82:C838` (start of play, `80:875F`) alternates that with the blank `82:C7D1` every 16 frames for `$80` frames, ended by a new B, Start or A press and skipped while a demo runs (`$0204` bit 9) (`82:C8EC-C948`). **Verified** (Mesen 2 probe outside the repository, `ref/re-fields/shots/f00/`): field `$00` shows `FIELD 0`. The continue logic also reads it: if the time counter `$0252` is 0 and (`$0204` bit 10 is set or byte 4 of the next field ≥ `$0C`, field 12 and up), the next field is replaced by following exit 0 (`$21`) up to 64 times. These are its only readers (`80:909D` is called from `80:85F1` and `82:C7F4` alone) | `80:909D`, `82:C7E3-C837`, `82:C838-C948`, `80:85E4-8613` |
| `$05` | 1 | music | `80:8571`, `80:88A5` |
| `$06-$0B` | 6 | actor types for slots 1-6 → `$0482-$048C` (slot 0 = 1, `81:ECE1`); definition pointer `$0490[2·slot]` = word `81:D3E9[2·type]` (bank `$81`) | `81:ECED-ED3E` |
| `$0C-$13` | 4×2 | spawn groups i = 0-3, one for each actor slot i+1 (record byte `$06+i`): byte `$0C+2i` → `$04A8[2i]`, the cost of one live actor of that slot; byte `$0D+2i` → `$04B0[2i]`, the group's limit. The slot spawns only while its wave (0-255) plus the total cost of live actors `$04C0` stays below the limit; limit 0 never spawns. Costs 0-120, limits 0-255 across the records ("Spawn groups" below) | `81:CB8B-CBBC`, `81:CBFD-CC71` |
| `$14-$1A` | 7 | object types for object slots 1-7 → `$0662-$066E` (slot 0 = 0); structure pointer `$0670[2·slot]` = word `82:A75B[2·type]` (bank `$82`), `$7E:5470` copy with bit 15 | `81:ED0C-ED7D` |
| `$1B` | 2 | water height in field pixels → `$0BB6`, `$0BB2`; `$0BBC=$0BBE = (h << 6) + $4000` | `81:ECB6-ECD0` |
| `$1D` | 2 | water routine, bank `$80`: `80:E5E4-E5F0` pushes (word − 1) and RTS jumps there each frame. `$E602` = RTS (still water); `$E603` = height = `$0BB6` + sine(`$0250`·8) (`80:8F0C`), sets `$0BB0/$0BB8/$0BBA/$0BBC` | `80:E5E1`, `80:E603-E64B` |
| `$1F` | 2 | time limit, BCD, byte `$1F` = seconds, `$20` = minutes → `$026E` | `80:E97B-E98C`, `80:E9FF-EA20` |
| `$21-$24` | 4 | next field for exit door 0-3 (`$043B & 3`), `$FF` = none | `80:85C8-85DF` |

Values across the 49 records (report): theme ∈ {0,1,2,4,5,6}; `$1D` ∈
{`$E602`, `$E603`}; water `$01E0-$01F4`; time 4:00-8:00.

## Loading sequence

A play pass (`80:855A`) runs `80:87F6` (scene init), `81:EC81` (field
variables), `80:E49A`, `80:E788`, `80:E501`, `80:8A81`, music, `82:CAA4`
(the pre-play lesson for fields `$00-$05` and `$27`, below), `82:C5BC`,
then `80:86FC`, which sets up and plays the field:

1. `80:86FE-8716`: `80:87F6`, `80:E97B` (time), `80:E49A`, `80:E788`
   (HUD), `80:E501` (HDMA), `80:8A81` (CGRAM).
2. `80:8718-872D`: `80:B5ED`, `80:C829`, `80:BE73`, `81:CB6D` (spawn
   groups from bytes `$0C-$13`, below), `81:9A88` (clears the 12 actor
   slots, `$026B` and `$04C0`), `81:D998`, `81:D270` (spawn wave seed,
   below). `81:D998` is not read here.
3. `80:8731`: **`80:AF87`** — decompress and place the field (below).
4. `80:8734`: `82:8097`; `80:8738`: `80:90AF` (player state from
   `$0400-$0406`).
5. `80:873D-8749`: VRAM overlap checks (`docs/gfx.md`).
6. `80:874B`: `80:B1EB` (BG1 map for the current scroll), `80:E3A9` (BG2
   picture), `80:9022` (OAM clear), `80:8A81`.
7. `80:875F` `82:C838`: the field number (record byte 4) blinks while the
   camera pans from where it is — (0, 0) after the title, `80:EC98-ECA7` —
   to the player, 6 px a frame along the longer axis (`82:C91B` →
   `82:C9C9-CA3B`); what is left of the pan when the blink ends, or all of
   it in a demo, is done at once under forced blank (`82:C95D-C976`). Then
   the frame loop `80:877B-87DB` until `$0202` bit 15.

`81:EC81` also clears `$7E:5300-53FF` and loads 16 colours from `81:EC52`,
clears VRAM words `$0000-$05FF`, reads bytes `$1B`, `$06-$0B`, `$14-$1A`,
then `81:ED87` (actor graphics) and `82:8037` (object init: for each
object slot `JSR ($0002,X)` with X = structure, `82:8075-8094`).

## The field stream

Decompressed size 12552 bytes, split by the callbacks of `80:AF87`
(`docs/gfx.md`):

| Offset | Size | WRAM | Content |
|--------|------|------|---------|
| `$0000` | 4096 | `$7E:4100` | cell map, 64×64 bytes, row-major (rows are `$40` apart: `80:B15B-B1A8` copies row 0 and row 63) |
| `$1000` | 8192 | `$7E:2000` | BG1 tilemap, 64×64 little-endian words (`80:B1FE-B21A`: row = 64 words); tile numbers relative, `80:AFC3-AFD3` adds `$022E` to every word |
| `$3000` | 2 | `$7E:5400` | N = number of tiles selected; first tile `$022E = $03F2 − N` |
| `$3002` | 256 | `$7E:5402` | tile selection mask, one byte per 8-tile chunk of the theme |
| `$3102` | 6 | `$7E:5502` | palette selectors for CGRAM palettes 2-7 |

Tilemap words are SNES BG entries: bits 0-9 tile, 10-12 palette, 13
priority, 14 H flip, 15 V flip.

**Field size and camera limits.** Every field is 64×64 tiles of 8×8 pixels
(512×512). The camera limits are the same constants for every field: the
camera routine `80:B25B` clamps X `$0218` to `0..$4000` and Y `$021A` to
`0..$4800` (10.6, `80:B2FF-B30E`, `80:B3B5-B3C4`), so the BG1 scroll
`$0210 = $0218 >> 6` runs 0-256 px and `$0212` 0-288 px (`80:B317-B31D`,
`80:B3CD-B3D3`): the 256×224 screen reaches every pixel of the field and
never passes its right or bottom edge (256 + 256 = 288 + 224 = 512). No
record byte is a limit (all 37 are accounted for above). The pre-play pan
of `82:C838` aims at the player clamped the same way (`82:C768-C7A0`: X
− `$2000` into `0..$4000`, Y − `$5C00` into `0..$4800`). The report lists
the extent of non-empty tiles.

### Cells (80:B03A-B083, 80:B15B)

After decompression `80:B03A` walks all `$1000` cells. Low 3 bits t:

- Only cell values 1-7 are acted on: 0 and every value ≥ 8 are skipped
  (`80:B03E-B042`).
- t = 1-3 → `JSR ($B082,X)`:
  - `80:B08A` (t = 1): if the following byte is 0, the pair becomes
    `01 03`. Otherwise it is **exit door** n−1 (n = following byte,
    `& 3`): `$04C2[2·door]` = cell index (a second door with the same
    number hangs, `80:B0A8`), pair → `02 03`. The door number is the index
    into record bytes `$21-$24` (`80:85CB`).
  - `80:B0B7` (t = 2) / `80:B0D0` (t = 3): following byte 0 → **player
    start**: `$0400` bit 0 = 1 (t = 2) or 0 (t = 3), the cell is cleared,
    `82:8000` converts the index to `$0404`/`$0406` (a second start hangs,
    `80:B0F6`). Following byte k ≠ 0 → **actor spawn** (`80:B107-B155`):
    slot k & 7 (7 = none), direction `$8001` (t = 2) or `$8000` (t = 3),
    pair → `03 03`; for slots 0-4 `$04C0 += $04A6[2·slot]`; if the slot
    has a definition, its code at `[$81:def+$14]` is called (RTL trick
    `80:B145-B155`).
- t = 4-7 → object slot t (record byte `$13+t`): `82:8593` →
  `JSR ($0006,X)` with the structure from `$0670[2t]` (`80:B063-B06C`).
  These handlers can rewrite tilemap words (fields `$25`, `$26`: a row of
  16 words replaced by one tile, **verified** from the WRAM dump).
- `80:B07E-B081`: the loader hangs if no player start was found
  (`$0406` = 0).

The high 5 bits are the cell's **shape** and the low 3 its **kind**
(collision, docs/physics.md §4: shape 0 empty, 1-8 the bottom 1-8 pixel
rows solid, 9-15 the top 7-1 rows, 16-19 floor slopes, 20-23 ceiling
slopes, row masks `81:99C8`; kind indexes `$0440-$0478`). Shapes in the 49
decoded cell maps: 0-9, 13, 16-23.

`80:B15B` then fills rows −4..−1 (`$7E:4000-40FF`) from row 0 and rows
64..67 (`$7E:5100-51FF`) from row 63, keeping the kind and mapping the
shape (`cell >> 3`) through two 32-byte tables (`80:B16D`, `80:B190`) that
hold only `$40` (shape 8, solid) and 0 (empty):

- `80:B1AB` (above row 0): `$40` for shapes 8-15 and 20-23, exactly the
  shapes whose top pixel row is solid (`81:99C8[8·s] = $FF`);
- `80:B1CB` (below row 63): `$40` for shapes 1-8 and 16-19, exactly those
  whose bottom pixel row is solid (`81:99C8[8·s + 7] = $FF`).

So a column solid at the field's top or bottom edge stays solid for four
more cells (32 px) beyond it, and an open one stays open; the pixel probes
reach those rows (`81:8800` adds `$20` to Y, Y ≥ `$200` and negative Y are
clamped, docs/physics.md §4).

### Object types (82:A75B)

Structures of five handler words (`+0` per-frame `82:80DD`, `+2` init
`82:8080`, `+4` `82:80AE`, `+6` cell placement `82:8595`, `+8` `82:8147`)
and a word parameter. Ids 0-4, `$0D`, `$12-$17` share `82:A7DC` (per-frame
`82:85EE`: conveyor colour cycling, `docs/gfx.md`); others: `$05`
`82:A7EB`, `$06` `82:A7FA`, `$07` `82:A809`, `$08` `82:A818`, `$09`
`82:A827`, `$0A` `82:A836`, `$0B` `82:A845`, `$0C` `82:A854`, `$0E`
`82:A863`, `$0F` `82:A872`, `$10` `82:A881`, `$11` `82:A890`. Their
behaviour is not read here; the handler addresses are entry points in
`tools/um_entries_gfx.txt`.

### Spawn groups (81:CB6D, 81:CBD0)

`81:CB6D` (set-up, `80:8718-872D`) makes four groups i = 0-3, group i for
actor slot i+1: `$04A8[2i]` = record byte `$0C+2i` (cost), `$04B0[2i]` =
byte `$0D+2i` (limit), `$04A0[2i]` = `$3C + $1E·i` (60, 90, 120, 150
frames to the first attempt) (`81:CB8B-CBBC`). `81:9A88` then clears
`$04C0`, and while the field is placed each spawn cell of slots 1-4 adds
its slot's cost (`80:B12B-B137`: `$04A6[2·slot]` = `$04A8[2·(slot − 1)]`;
slots 5 and 6 add nothing, and no spawn cell in the 49 maps uses slot 0).

Every play frame `81:CBD0` (`80:87A5`; `80:8662` in the ending) takes each
group whose slot has an actor type (`$0482[2i]` ≠ 0, `81:CC04`):

1. `$04A0[2i]` ≠ 0: decrement it, nothing more (`81:CC09-CC11`).
2. Otherwise w = wave(i) (below); if w + `$04C0` ≥ `$04B0[2i]` (unsigned),
   nothing this frame (`81:CC13-CC22`).
3. Otherwise try to make the actor (`81:CC24-CC2D` → `81:CC76`): a free
   slot among the 12 at `$0800` (`81:CCB4`), set up as actor type 1 (slot
   0's definition) with the slot number in `+$26` (`81:CDF0`), which runs
   the slot's own init `[$0490[2·slot]] + 2`; either can refuse (carry).
   On success `$026B` += 1 (`81:CC83`), the box `+$10/+$12` comes from the
   slot's definition bytes `$19/$18`, `$04A0[2i] = $3C`, `$04C0 +=
   $04A8[2i]`, and sound effect `$0D` is requested (`81:CC34-CC64`). A
   refused attempt is tried again the next frame.

An actor removed through `81:9BF7` gives its slot's cost back: `81:9C22`
subtracts `$04A8[2·(slot − 1)]` (slot = low byte of `+$1E`, slots 1-4 only)
from `$04C0`, floor 0, and `$026B` −= 1 (`81:9C18`). So `$04C0` is the total
cost of the live slot 1-4 actors, the limit is a group's budget for that
total, and the cost is one actor's share of it.

wave(i) is `81:D2C3` called with A = `$80·i` (`81:CBBF-CBCB`): it indexes
the table `81:8000` with four phase words `$04B8-$04BE` plus A, sums the
terms through the Mode 7 multiplier (`$211B/$211C` → `$2135`) and folds the
9-bit result to 0-255 (`81:D338-D340`). `81:D270` (`80:872D`) seeds the
phases from the field number through `81:D346`, a copy of the random
number routine on `$023C`, and `81:D298` (`80:87D2`, every play frame)
adds `$44`, `$36`, `$54` and `$90` to them. The wave therefore depends
only on the field and the frame count.

**Verified** (`mesen/lesson_probe.lua`, hook on `81:CC1F`, logs in
`ref/re-fields/`, no input after Start): field `$00` (groups `3C/64`,
`28/64`, two slot-1 start cells, `$04C0 = $78`) never passed step 2 in 3000
frames; field `$16` (`14/FF`, `32/DC`) passed it on most frames, made 8
actors, and every spawn and removal moved `$04C0` by exactly the cost (84
events, 0 mismatches); wave values seen: 0-255. Most passing attempts in
field `$16` were refused in step 3 (open, below).

## Pre-play lesson (82:CAA4)

Before the play set-up of a pass (`80:857C`), so again after a lost life,
but not for the attract demo (`80:88B2-88E1`) or a replay (`80:8877-88B0`),
which go straight to `80:86FC`.

- `82:CAA8-CABE`: the field is looked up in `82:CD95` (word field, word
  pointer, ended by a negative word); only `$00-$05` and `$27` are there,
  `$05` and `$27` sharing `82:CE9E`. Any other field returns at once
  (`82:CAA3`).
- Set-up (`82:CAC3-CB2E`): the tilemap `$7E:2000-3FFF` and the cells
  `$7E:4000-51FF` are cleared; 64 words from `82:CEEB` go to VRAM word
  `$2000` (4bpp tiles `$200-$203`) and 16 colours from `82:CECB` to the
  palette-2 shadow `$7E:5240`; then `80:90AF`, `80:B5ED`, `80:C829`,
  `80:BE73`, `81:9A88`, `81:D998` (through `80:8A04`).
- The entry's data (`82:CB34-CC32`): 3-byte records (x, y, n) while the
  second byte is below `$80`, each n solid 2×2-cell blocks from cell (x, y)
  rightwards — the cells become `$40` (shape 8, kind 0) and the tilemap one
  of four quads at `82:CF6B` (tiles `$200-$203`, palette 2) picked by
  whether the cell to the left and the cell above are solid
  (`82:CB5A-CBA0`); then a word → `$0400` (player flags, bit 15 set), bytes
  x, y → `$0404 = x << 6`, `$0406 = (y << 6) + $4000` (pixels); a byte
  pair (x, y) that, if x ≠ 0, puts an actor in slot `$0800` at those pixels
  with the definition `$0494`, the field's actor slot 2 (record byte `$07`)
  (`82:CBD6-CC1C`); a word → `$0250`, minus the length in frames; and from
  there the pad script (`$0267` = its address − 2, `$0269 = 1`).
- `82:CC3D-CC98`: the camera is saved and put at (0, 0); `80:B1EB`,
  `80:E97B`, `80:E9FF`; HDMA off (`$021C = 0`), `$212C = $11` (BG1 and OBJ
  only), colour 0 black, `$0202 = $0100` (bit 8: `80:8B34` leaves `$0240`
  alone), CGRAM upload, screen on.
- Every frame (`82:CC9C-CD16`): `INC $0250`; a new press of B, Start or A
  on the real pad (`$0240 AND $0270`, `$0270 = NOT $0240`) ends the lesson
  (`82:CCB5-CCC9`); otherwise `82:CD66` puts the script's pad word in
  `$0240` — 2-byte records, buttons then frames, `$0240 = ((b AND $8F) <<
  8) OR ((b << 1) AND $E0)`: bit 7 B, 6 A, 5 X, 4 L, 3-0 Up, Down, Left,
  Right — and the play routines run: `80:8B34`, `80:972F` (player),
  `81:9AA0` (actors), `81:DA2E`, `80:BEA2` (line), `80:9036`, `80:A4E1`,
  `81:E72A`, `81:E770`, `80:B604`, `80:9048`. No camera, water or timer.
  It ends when `$0250` reaches 0.
- End (`82:CD18-CD65`): forced blank (`80:8A27`), HDMA channels 6/7 back
  on `$0B80`/`$0B98`, sound effect `$1A`, camera restored.

So the lesson is the game's own player, line and actor code playing a
scripted pad in a black room. The data, decoded from the ROM (buttons as in
docs/physics.md §2, each followed by its frame count; positions in pixels),
and what the game does with it:

| Field (shown as) | Data | Frames | Room and start | Script, and what it does |
|---|---|---|---|---|
| `$00` (0) | `82:CDB3` | 360 | two block towers with a gap; player at (176, 114) on the right one, facing left | idle 64, A 56, Left+A 10, B+Left+A 11, …, Down+A 21, Down+Right+A 26, Down+A 29, …, A 24: casts left across the gap and hooks the left tower, jumps off, hangs and reels in, lands on the left tower |
| `$01` (1) | `82:CDED` | 330 | one long floor; player at (184, 106) facing left; an actor of the field's slot 2 at (72, 106) | idle 52, A 60, B+A 9, B+Left+A 3, Left+A 8, A 40, Down+A 94: hooks the actor and reels it in until it is gone |
| `$02` (2) | `82:CE0D` | 360 | floor, a ledge up right, a ceiling block; player at (104, 154) facing right | idle 32, Right 12, idle 25, Up 12, Up+A 12, A 43, Down+A 85, A 59, Right+A 15, Right 17: casts up, hooks the ceiling block, pulls up, swings right and lets go onto the ledge |
| `$03` (3) | `82:CE37` | 240 | a low step against a tall column; player at (144, 114) facing left | idle 112, Left 3, B+Left 16, Left 42: jumps at the column and climbs onto it (no line) |
| `$04` (4) | `82:CE5B` | 540 | two floors with a gap, a ceiling block; player at (64, 146) facing right | idle 16, Right 19, idle 16, Up 4, Up+A 10, A 17, Down+A 51, A 23, then Left+A / Right+A in turn (32, 43, 66, 55, 47, 28), Right 37: hooks the ceiling, pulls up, swings, lets go and lands on the right floor |
| `$05` (10), `$27` (5) | `82:CE9E` | 330 | a ledge above a block; player at (128, 34) on the ledge facing right | idle 64, Right 13, idle 19, Down 3, Down+A 7, A 20, Right+A 19, Up+A 26, A 48, Left+A 16, Left 1, idle 15, Right 8: hooks the ledge's edge below him, walks off, pays out line to descend, swings left, lets go onto the block |

**Verified** (`mesen/lesson_probe.lua`, `ref/re-fields/`,
screenshots every 30 lesson frames, the field forced at `82:CAA4` or for
the whole pass): each entry ran for the listed number of frames and the
screenshots show the rooms and the actions in the table.

## Report (Phase 2 questions)

`python tools/um_fields.py` (writes `../screenshots/fields/field_XX.png`,
`cells_XX.png`, `bg2_theme_T.png`, `fields_report.txt`):

- **Loopy BG map:** every field's BG1 is exactly 64×64 tiles, so it fits a
  64×64-cell BG map with no reduction.
- **Tiles:** 147-502 tiles are uploaded per field; distinct 8×8 patterns
  per field max 502 (field `$16`), 498 when H/V flips are folded.
- **Subpalettes:** BG1 uses at most 6 palettes (CGRAM 2-7) on non-empty
  tiles; some tilemap words carry palette 0 on fully transparent tiles.
  BG2 (picture) uses palette 0 only (16 colours, `80:E47A`), 896 16×16-half
  tiles per theme (699-896 distinct).
- **Priority bit** (tilemap bit 13) set on some tiles in 44 of 49 fields.

## Verification

`mesen/comp_probe.lua` (`FIELDS=all`, `START=n` to resume; each Mesen run
stopped after 16 fields, so four runs) forces each distinct record at
`80:88BB` and dumps WRAM at `80:8757`, VRAM/CGRAM and screenshots 60/120/240
frames later; the natural demo run (field `$27`) screenshots every 30
frames. `python tools/um_fields.py --verify <ref>/gfx/... --shots ...`:

- tilemap words equal (4096/4096) for 45 of 49 fields; `$0F` 4052, `$25`
  4080, `$26` 4064, `$3A` 4076 — every differing word lies in a row of
  object cells (low bits 6) rewritten by the object placement (above);
- tile count and mask equal for all 49; tile bytes equal to VRAM for all
  tiles of all 49 fields;
- cells: 3597-4094 of 4096 equal; the rest are cells rewritten by
  `80:B08A-B11F` and the object handlers;
- CGRAM: see `docs/gfx.md`; screenshot BG1 pixel agreement: see
  `docs/gfx.md` ("Verified render").

## Open questions

- What an actor type's init (`[$0490[2·slot]] + 2`, reached from a spawn
  group through `81:CDF0`) checks before it lets a spawn attempt succeed.
  In field `$16` most attempts that passed the budget test were refused
  there (Mesen 2 log, "Spawn groups"); the init routines belong to the
  actor systems and are not in `build/gfx.lst` (`81:CDF0` was decoded with
  `tools/dis65816.py --entry`).

## WRAM

| Address | Size | Meaning | Evidence |
|---------|------|---------|----------|
| `$023C` | 2 | random state for the spawn waves (field number at set-up, stepped by `81:D346`) | `81:D278`, `81:D35D` |
| `$0250` | 2 | (pre-play lesson) minus the frames left, `INC` a frame | `82:CC29`, `82:CCA9`, `82:CD13` |
| `$0267/$0269` | 2+2 | (pre-play lesson) script record address in bank `$82` / frames left in it | `82:CC2C-CC32`, `82:CD66-CD7C` |
| `$026B` | 2 | number of live actors | `81:9A8C`, `81:CC83`, `81:9C18` |
| `$0270` | 2 | (pre-play lesson) NOT of the previous frame's `$0240`, for new presses | `82:CC84`, `82:CCB5-CCC2` |
| `$0400` | 2 | player flags, bit 0 = facing from the start cell | `80:B0E1-B0E9`, `80:90B3` |
| `$0404/$0406` | 2+2 | player start position (from `82:8000`) | `80:B0FE`, `80:B103` |
| `$0480` | 2 | actor slot 0 type (= 1) | `81:ECE4` |
| `$0482-$048C` | 6×2 | actor types, record `$06-$0B` | `81:ECFE` |
| `$0490-$049E` | 8×2 | actor definition pointers (bank `$81`) | `81:ED36`, `80:B13A` |
| `$04A0` | 4×2 | spawn group i: frames to the next attempt (`$3C + $1E·i` at set-up, `$3C` after a spawn) | `81:CB98`, `81:CC09-CC11`, `81:CC54` |
| `$04A8` | 4×2 | spawn group i: cost of one live actor of slot i+1 (record byte `$0C+2i`) | `81:CBA3`, `81:CC57`, `81:9C33` |
| `$04B0` | 4×2 | spawn group i: limit for wave + `$04C0` (record byte `$0D+2i`) | `81:CBAD`, `81:CC1F` |
| `$04B8-$04BE` | 4×2 | spawn wave phases, seeded from the field number, `+$44 +$36 +$54 +$90` a frame | `81:D27F-D294`, `81:D298-D2C2`, `81:D2C7` |
| `$04C0` | 2 | total cost of the live slot 1-4 actors (start cells, spawns, removals; floor 0) | `80:B137`, `81:9A8F`, `81:CC5E`, `81:9C3B` |
| `$04DC/$04DE`, `$04E0-$04FF` | 2+2, 16×2 | frame counter / running sum and ring of `$0406 >> 4` (player Y), one sample every 4 frames; no reader outside `81:CBD0` in `build/gfx.lst` | `81:CB71-CB89`, `81:CBD4-CBFA` |
| `$04C2-$04C8` | 4×2 | exit door cell index, doors 0-3 | `80:B0AB`, `80:B026` |
| `$0660` | 2 | object slot 0 type (= 0) | `81:ED09` |
| `$0662-$066E` | 7×2 | object types, record `$14-$1A` | `81:ED1D` |
| `$0670-$067E` | 8×2 | object structure pointers (bank `$82`) | `81:ED4E`, `80:B065`, `82:8075` |
| `$0BB0` | 2 | water phase / offset | `81:ECD6`, `80:E638` |
| `$0BB2` | 2 | water height (field pixels) | `81:ECC0`, `80:E629`, `80:E670` |
| `$0BB6` | 2 | water base height | `81:ECBD`, `80:E626` |
| `$0BBC/$0BBE` | 2+2 | `(height << 6) + $4000` | `81:ECCD`, `80:E648` |
| `$026E` | 2 | time left, BCD (`$026F` minutes, `$026E` seconds) | `80:E98C`, `80:E9E2` |
| `$026D` | 1 | frames to the next second (60) | `80:E989`, `80:E994` |
| `$7E:4000-40FF` | | border rows above row 0 | `80:B172` |
| `$7E:4100-50FF` | 4096 | cell map 64×64 | `80:AFAD`, `80:B03A` |
| `$7E:5100-51FF` | | border rows below row 63 | `80:B195` |
| `$7E:5460-546F` | 8×2 | copy of actor types | `81:ED5E` |
| `$7E:5470-547F` | 8×2 | copy of object types, bit 15 = present | `81:ED74` |
