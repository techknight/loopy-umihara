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
| `$04` | 1 | field number used by the continue logic: if the time counter `$0252` is 0 and (`$0204` bit 10 is set or byte 4 of the next field ≥ `$0C`), the next field is replaced by following exit 0 (`$21`) up to 64 times | `80:909D`, `80:85E4-8613`, `82:C7F4` |
| `$05` | 1 | music | `80:8571`, `80:88A5` |
| `$06-$0B` | 6 | actor types for slots 1-6 → `$0482-$048C` (slot 0 = 1, `81:ECE1`); definition pointer `$0490[2·slot]` = word `81:D3E9[2·type]` (bank `$81`) | `81:ECED-ED3E` |
| `$0C-$13` | 4×2 | per spawn group i = 0-3: `$04A8[2i]` = first byte, `$04B0[2i]` = second, `$04A0[2i]` = `$3C + $1E·i` (meaning open) | `81:CB8B-CBBC` |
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
(pre-play sequence for fields in `82:CD95`: `$00-$05`, `$27`), `82:C5BC`,
then `80:86FC`, which sets up and plays the field:

1. `80:86FE-8716`: `80:87F6`, `80:E97B` (time), `80:E49A`, `80:E788`
   (HUD), `80:E501` (HDMA), `80:8A81` (CGRAM).
2. `80:8718-872D`: `80:B5ED`, `80:C829`, `80:BE73`, `81:CB6D` (bytes
   `$0C-$13`), `81:9A88`, `81:D998`, `81:D270` (actor systems; not read
   here).
3. `80:8731`: **`80:AF87`** — decompress and place the field (below).
4. `80:8734`: `82:8097`; `80:8738`: `80:90AF` (player state from
   `$0400-$0406`).
5. `80:873D-8749`: VRAM overlap checks (`docs/gfx.md`).
6. `80:874B`: `80:B1EB` (BG1 map for the current scroll), `80:E3A9` (BG2
   picture), `80:9022` (OAM clear), `80:8A81`.
7. `80:875F` `82:C838`, then the frame loop `80:877B-87DB` until `$0202`
   bit 15.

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

**Field size.** Every field is 64×64 tiles of 8×8 pixels (512×512). The
report lists the extent of non-empty tiles; the camera limits are not read
here.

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

`80:B15B` then fills rows −4..−1 (`$7E:4000-40FF`) from row 0 and rows
64..67 (`$7E:5100-51FF`) from row 63, mapping `cell >> 3` through
`80:B1AB` / `80:B1CB` and keeping the low 3 bits. What the high 5 bits
mean for collision is outside this document (values in the 49 decoded
cell maps: 0-9, 13, 16-23).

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

- Meaning of record byte 4 beyond the continue rule, and of bytes
  `$0C-$13` (`$04A0/$04A8/$04B0`).
- Cell high 5 bits and tables `80:B1AB`/`80:B1CB` (collision; belongs with
  the physics work).
- Field camera limits, and what `82:CAA4` shows for fields `$00-$05` and
  `$27` (`82:CD95`: word field, word pointer, `$FFFF` end).

## WRAM

| Address | Size | Meaning | Evidence |
|---------|------|---------|----------|
| `$0400` | 2 | player flags, bit 0 = facing from the start cell | `80:B0E1-B0E9`, `80:90B3` |
| `$0404/$0406` | 2+2 | player start position (from `82:8000`) | `80:B0FE`, `80:B103` |
| `$0480` | 2 | actor slot 0 type (= 1) | `81:ECE4` |
| `$0482-$048C` | 6×2 | actor types, record `$06-$0B` | `81:ECFE` |
| `$0490-$049E` | 8×2 | actor definition pointers (bank `$81`) | `81:ED36`, `80:B13A` |
| `$04A0/$04A8/$04B0` | 4×2 each | from record `$0C-$13` (open) | `81:CB98-CBAD` |
| `$04C0` | 2 | sum of `$04A6[2·slot]` over spawn cells (open) | `80:B137` |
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
