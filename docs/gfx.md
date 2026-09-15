# Graphics formats and PPU use

Addresses are SNES `BB:AAAA`, read from `build/gfx.lst` (`tools/dis65816.py`
with `tools/um_entries.txt` and `tools/um_entries_gfx.txt`). Claims marked
**verified** were checked against Mesen 2 with the script named; everything
else is from the code or data. Level records and maps are in
`docs/fields.md`.

## Decompressor (80:8F34)

Input: `$80-$82` 24-bit source, X = output offset in `$7E`, `$83-$85`
callback address, `$86` (word) bytes until the callback. DB is set to the
source bank and Y walks the source (`80:8F34-8F3D`); Y is 16-bit and the
bank never changes, so a stream must end inside its bank (two field streams
end exactly at `$FFFF`).

Setup (`80:8F41-8F53`): `$90` = output position, `$92` = ring index 0,
`$C0-$CF` (16-byte history ring) cleared.

Loop:

1. `80:8F57`: flag byte into `$88`, `$89` = 8.
2. `80:8F61-8F6C`: read the next byte c; shift `$88` left; the bit shifted
   out (MSB first) selects the path.
3. Flag 0, literal (`80:8F6E-8F86`): c → `$7E:[$90]`, `$90`+1, c →
   `$C0+[$92]`, `$92` = (`$92`+1) & `$0F`.
4. Flag 1, copy (`80:8F9E-9011`), `$8C` = c:
   - n = c >> 4 (`80:8FA2-8FA6`). n ≠ 0: count = n + 1.
   - n = 0: read b (`80:8FAB-8FB2`). b ≠ 0: count = b + 1.
   - b = 0: read a word w, low byte first (`80:8FB4-8FC1`). w = 0 ends the
     stream (`80:8FC5` → `80:901E`: PLB, RTL). Otherwise count = w + 1.
   - Count → `$8A` (`80:8FC7`). Start slot Y = ((c & $0F) | $FFF0) + `$92`,
     masked to `$0F` (`80:8FCA-8FD9`), i.e. `($92 + (c & $0F)) & $0F`.
   - Each copied byte is `$C0+Y`, written to the output and to the ring at
     `$92`; `$92` and Y both step mod 16 (`80:8FDC-8FFA`).

   Since `$92` is the next slot to write, slot `$92+o` holds the byte
   written 16−o bytes ago: a back-reference of distance 16−o (o = 0 → 16)
   into a zero-initialised history, allowed to overlap (runs).
   Lengths: 2-16 (one byte), 2-256 (two bytes), 2-65536 (four bytes).
5. After every output byte `$86` (16-bit) is decremented
   (`80:8F84`, `80:8FFB`); at 0 the routine pushes its return address and
   `JML [$83]` (`80:8F88-8F8F`, `80:8FFF-9006`). The callback returns with
   RTL to `80:8F92` / `80:9009` (`REP #$30; PLB; PLY`), having moved `$90`
   and re-armed `$86` (and possibly `$83`). The ring is untouched by
   callbacks.
6. `$89` counts down the 8 flags (`80:8F98`, `80:9014`).

`tools/um_comp.py` implements this. **Verified**:
`mesen/comp_probe.lua` hooks `80:8F34/8F41/8F88/8F92/8FFF/9009/901E` and
dumps every output segment and the final Y; `um_comp.py --selftest` matches
all 61 streams the field loader uses (49 field, 6 theme A, 6 theme B), byte
for byte and in compressed length. Golden SHA-1s: `test/golden/comp_sha1.txt`.

Callers: only the field loader `80:AF87` (`80:AFB0`, `80:B000`, `80:B019`).

## Field graphics loading (80:AF87)

Called from the field set-up `80:86FC` at `80:8731`. See `docs/fields.md`
for the record. Three streams:

| Call | Source | Output, callbacks |
|------|--------|-------------------|
| `80:AFB0` | record bytes 0-2 | `$7E:4100` ($1000 bytes, cell map) → `80:AEBE`: `$90=$2000`, `$86=$2000` (tilemap words) → `80:AED3`: `$90=$5400`, `$86=$108`, re-arming itself |
| `80:B000` | theme table `80:AE80 + 8·(byte 3 & 7)`, bytes 0-2 | `$7E:5600` ($1E0 bytes) → `80:AEE8` (palettes, below), then `$90=$5502`, `$86=$100`, callback `80:AF38` per chunk |
| `80:B019` | same entry bytes 3-5, skipped if the word is 0 (`80:B005-B008`) | `$7E:5502`, `$86=$100`, callback `80:AF38` (still armed) |

Theme table `80:AE80` (8 bytes: 24-bit A, 24-bit B, 2 unused):

| Theme | A | B | used by fields |
|-------|---|---|----------------|
| 0 | `8E:8000` | `8D:8000` | yes |
| 1 | `8B:8000` | `8C:8000` | yes |
| 2 | `91:8000` | `93:8000` | yes |
| 3 | `8E:8000` | `8D:8000` | no record uses it |
| 4 | `8A:8000` | `92:8000` | yes |
| 5 | `94:8000` | `94:C092` | yes |
| 6 | `90:8000` | `95:B680` | yes |
| 7 | `7F:8000` | 0 | no record uses it |

Stream A decompresses to 33248 bytes ($1E0 + 1024·32), B to 32768
(1024·32): 2048 tiles per theme.

### Tile upload (80:AF38)

`$96` counts chunks across both theme streams (reset at `80:AF35`). For
chunk k (the $100 bytes just written at `$7E:5502`), mask byte
`$7E:5402+k` (from the field stream) is shifted right 8 times
(`80:AF3C-AF7A`); for each set bit j, the 32 bytes at chunk offset 32·j are
written as 16 words to VRAM at word address `$94` and `$94` += `$10`
(`80:AF4D-AF69`). `$94` starts at `$022E · 16` (`80:AF2C-AF33`), so
selected tiles are numbered consecutively from tile `$022E`, where
`$022E = $03F2 − word $7E:5400` (`80:AFB6-AFBE`). Tiles are SNES 4bpp
planar (32 bytes: 8 rows of planes 0/1, then 8 rows of planes 2/3).

`80:873D-8749`: the set-up hangs (`BCS` to itself) if `$0230 − 1 ≥ $022E`
or ≥ `$200`, where `$0230` is the top of the actor tiles uploaded by
`81:ED87` (`81:EDCD`, `81:EE24`), so BG1 field tiles and actor tiles never
overlap in VRAM.

### Palettes

- `80:AEE8` (after the $1E0 palette bytes): for i = 0..5, v = byte
  `$7E:5502+i` (from the field stream), MVN 32 bytes from
  `$7E:55E0 + ((v << 5) & $1E0)` to `$7E:5240 + 32·i`. So v selects one of
  the 15 palettes at `$5600` (v = 1..15; v = 0 would read `$55E0`, which no
  record uses), copied to CGRAM palettes 2-7 (colours `$20-$7F`).
- `80:E3C1-E3CA`: 16 colours from `80:E47A` → colours 0-15 (BG2 picture
  palette and backdrop).
- `81:EC91-EC9A`: 16 colours from `81:EC52` → `$5300` (colours `$80-$8F`,
  OBJ palette 0); `81:ED87`/`81:EF5D-EFB5` load actor palettes into the
  shadow.
- CGRAM is uploaded whole by `80:8A81` (512 bytes) during set-up, and in
  part by the NMI from `$0238/$023A` (`80:837E`).

**Verified** (`um_fields.py --verify`): tiles 100% equal to VRAM for all 49
fields; CGRAM `$00-$0F` and `$20-$7F` equal for 45 fields; the other four
(`$00`, `$14`, `$2E`, `$3C`, all with object type 4 in record bytes
`$14-$1A`) differ only in colours `$71-$74`, which are rotated at run time
(below).

### Palette cycling (82:85EE)

Object type structure `82:A7DC` (ids 0-4 in `82:A75B`) handler word 0:
when the accumulated `$0450,Y` crosses a `$40` boundary it rotates
colours `$71-$74` (`$7E:52E2-52E8`) one step, direction by sign
(`82:8605-862A` / `82:863B-865A`), and requests an NMI upload of 6 colours
from `$71` (`82:862E-8637`, `82:865D-8666`). Found with
`mesen/cgram_writer_probe.lua` (write at `82:865D`), then read in the
listing.

## BG layers during play

Mode 1 throughout (`$2105` is written only by the register tables, below).

| Layer | Content | Tiles | Map | Set by |
|-------|---------|-------|-----|--------|
| BG1 | the field, 64×64 8×8 tiles (512×512 px) | tile `$022E`-`$03F1` from the theme streams | VRAM words `$4000-$47FF` | `80:AF87`, `80:B1EB`, NMI |
| BG2 | theme picture, 32×7 16×16 characters (512×112 px) | `$7000` bytes 4bpp from `80:E45B[theme]` at VRAM word `$4800` (BG2 chr base `$4000`, i.e. BG2 tile `$80`) | 7 rows at BG2 map word `$3F20` | `80:E3A9` |
| BG3 | HUD (time, digits) | `80:E49A`, `80:E788` | VRAM words `$0400+` (`$2109=$04`) | `80:E788`, `80:E9FF` |
| OBJ | actors | from `$0120` (`81:ED94`) | | `81:ED87` |

Register values (`80:8464` via `80:84B4`): `$2107=$41` (BG1 map `$4000`,
64-wide flag), `$2108=$3C`, `$2109=$04`, `$210B=$40` (BG1 chr 0, BG2 chr
`$4000`), `$2105=$29`.

**BG1 map writes.** `80:B1EB` fills the visible 32 rows from the scroll:
for field row r (from `($0212 − 16) & $1F8`), the left 32 words go to VRAM
word `$4000 + (r mod 32)·32` and the right 32 to `$4400 + (r mod 32)·32`
(`80:B1F4-B250`). **Verified** by searching the VRAM dump for field rows
(field row 40 col 16 at word `$4110`, col 48 at `$4510`; row 60 col 40 at
`$4788`). The displayed image nevertheless equals the 64×64 field at
(`$0210`, `$0212`) (below); how `$2107=$41` maps that 32×64 arrangement
onto the screen is **open** (see open questions).

**BG2 picture** (`80:E3AB-E459`): row r (0-6) of 32 entries starts at
A = `$80 + $20·r` and consists of 8 entries A, A+2, …, then 8 from A+`$1C0`,
8 from A+`$E0`, 8 from A+`$2A0` (`80:E40D-E458`). Entries step by 2 and
`$2105` bit 5 is set, consistent with 16×16 BG2 characters. The 2×2
composition (t, t+1 / t+16, t+17) is Mesen's interpretation ("largeTiles"),
not stated by the code. BG2 vertical/horizontal scroll per line comes from
HDMA channel 5 (`80:E568`): `$70` lines with H=0, V=`$18F` (map y 400+),
then V=`$11F`.

**Verified render**: `tools/um_fields.py --verify` over 49 fields and 29
demo frames of field `$27` (`mesen/comp_probe.lua`). With a still camera
the BG1 pixels above the water line match the screenshot at
(`$0210`, `$0212`) for 93-99.8% of opaque pixels (sprites and the HUD
account for the rest), e.g. field `$27` d=840 13228/13280, field `$0A`
25233/25302. Frames with a moving camera score lower at the logged scroll
and recover when shifted by the camera's motion (field `$27` d=150: 96.4%
at +5 px vertically; d=450: 99.4% at +4 px horizontally), i.e. the state
is logged a few pixels of motion away from the captured frame. BG2 picture
pixels: 87-99% (same timing effect).

## HDMA, IRQ and the water line (play)

`80:E501` (called from `80:8569`, `80:870A`, `80:8846`, `80:EBD7`):

| Channel | Setting | Target | Table |
|---------|---------|--------|-------|
| 5 | `$4350=$0F03` (mode 3) | `$210F/$2110` BG2 H/V | `80:E568` (ROM) |
| 6 | `$4360=$2C00` (mode 0) | `$212C` main screen | `$00:0B80` (built from `80:E5A3`, `80:E50A`) |
| 7 | `$4370=$1103` (mode 3) | `$2111/$2112` BG3 H/V | `$00:0B98` (from `80:E5B6`) |

`$021C = $E0` (`80:E564`); the NMI copies `$021C` to `$420C` every frame
(`80:83D2`).

**Water.** `80:E65C`, every frame of play (`80:864E`, `80:878D`,
`80:EB59`), toggles `$0202` bit 0:

- odd frames (`80:E64C`): channel 6 table = one entry `$01,$13` → `$212C=$13`
  (BG1, BG2, OBJ) on all lines; `$0BC0 = $0A`;
- even frames (`80:E66A-E6E5`): `$0BC0 = 8`; `$4209` (V-IRQ line) =
  `$0BB2 − $0212` (the water line on screen), or `$0106` if that is ≥
  `$DF`. The channel 6 table keeps its fixed head from `80:E5A3`
  (`$0B80-$0B8B`: 64 lines `$13`, 16 `$17`, 32 `$13`, 8 `$17`, 24 `$13`,
  8 `$17` — BG3 on for lines 64-79, 112-119 and 144-151, the HUD rows)
  and from `$0B8C` continues with `$13` up to 8 lines above the water line,
  then up to 8 lines of `$17` (the BG3 wave row), then `$13`
  (`80:E697-E6E3`). Channel 7 scrolls BG3 so the wave row sits there:
  `$0BA8 = $0210 − $0BB0`, `$0BAA = $5F − (water line)` (`80:E684-E694`).

The IRQ (`80:8433`) writes `$2100 ← $0BC0` at the V-IRQ line: below the
water the screen alternates between brightness 8 and 10, and BG3 (HUD and
wave row) is shown only on even frames — 30 Hz flicker instead of colour
math. `$0BB2` is the water height (`docs/fields.md`).

## Register writes per scene

`$2105`, `$212C/$212D`, `$2130/$2131`, `$420C` (via `$021C`). Direct writes
found by `lst.py grep` over the whole listing; indexed writes are the two
register tables.

| Scene / routine | `$2105` | `$212C` | `$212D` | `$2130/$2131` | `$021C` (`$420C`) | Other |
|-----------------|---------|---------|---------|---------------|-------------------|-------|
| Reset `80:8014` | | | | | `$420C=0` | |
| Register table `80:8464` via `80:84B4` (`80:84ED`, `80:84F4`) | `$29` | 0 | 0 | 0/0 | `$420C=0` (`80:84AB`) | `$2107=$41 $2108=$3C $2109=$04 $210B=$40`, `$2133=0` |
| Boot screen `82:D9BD` (`80:84F0`), table `82:D996` | `$01` | `$01` | 0 | 0/0 | 0 (`82:DA77`) | `$2107=$40`, `$210B=0`, CGRAM from `97:E640` inverted (`82:DA37`), `$4209=$0106` |
| Scene init `80:87F6` | | | | | 0 (`80:881B`) | forced blank `80:8A2B` (`$420C=0` direct) |
| Title `80:EBC6` | | `$07` (`80:EBF6`) | | | `$E0` then `$20` (`80:EBE1`) | |
| Field play `80:86FC` loop | | HDMA ch.6 (`$13`/`$17`) | | | `$E0` (`80:E564`) | IRQ brightness, above |
| Play end `80:8618` | | `$13` (`80:8656`) when `$0272` = 0 | | | `$20` (`80:86A3`) | |
| Pre-play sequence `82:CAA4` (`80:857C`), fields in `82:CD95` | | `$11` (`82:CC79`) | | | 0 (`82:CC6E`) | HDMA ch.6/7 tables re-pointed to `$0B80/$0B98` (`82:CD21-CD3A`) |
| Game over `82:DC3A` (`80:85BB`) | | `$06` (`82:DC7B`) | `$10` | `$02/$02` (`82:DC81`), cleared at `82:DCD2` | `$20` (`82:DC73`) | `$2132=$E0` (`82:DC88`): add OBJ subscreen to BG2 |
| Replay/attract menu (`82:ABxx`) | | HDMA ch.6 from `80:E595`/`80:E59C` (`82:AC0D-AC21`) | | | `$60` (`82:AC00`), `$E0` (`82:AD19`) | `$2109=0`→`$04` (`82:AC26`, `82:AD31`), `$0BC0=$0F` |

`$2126-$212B` (windows) and `$212E/$212F` are never written directly.
Which game screens `82:ABxx` and `82:CAA4` are is inferred from their
callers only (open).

## Open questions

- BG1 VRAM arrangement: `80:B1EB` writes a field row's halves to
  `$4000+(r mod 32)·32` and `$4400+(r mod 32)·32`, while `$2107=$41`
  declares a 64-wide map at `$4000`; the screenshots match the 64×64 field.
  The scroll-update path (NMI queue and the routine that feeds it during
  scrolling) has not been read, so the exact wrap rule is open. The port
  does not need it (it renders the 64×64 field), but a pixel-exact
  comparison near map wrap points might.
- BG2 16×16 characters (`$2105` bit 5): the 2×2 tile order is taken from
  the emulator; confirm against hardware documentation.
- Meaning of HDMA tables `80:E595`/`80:E59C` and of the scenes at
  `82:ABxx`/`82:CAA4`.

## WRAM

| Address | Size | Meaning | Evidence |
|---------|------|---------|----------|
| `$0080-$0082` | 3 | decompressor source pointer | `80:8F39-8F3D` |
| `$0083-$0085` | 3 | decompressor callback | `80:8F8F`, `80:AF9E` |
| `$0086` | 2 | bytes until callback | `80:8F84`, `80:AFAB` |
| `$0088/$0089` | 1+1 | flag byte / flags left | `80:8F5B-8F5F` |
| `$008A` | 2 | copy count | `80:8FC8`, `80:900D` |
| `$008C` | 1 | copy control byte | `80:8F9E` |
| `$0090` | 2 | output offset in `$7E` | `80:8F41`, callbacks |
| `$0092` | 2 | history ring index | `80:8F82`, `80:8FF3` |
| `$0094` | 2 | tile upload VRAM word address | `80:AF33`, `80:AF52` |
| `$0096` | 2 | tile chunk index | `80:AF35`, `80:AF3A` |
| `$00C0-$00CF` | 16 | decompressor history ring | `80:8F45`, `80:8F79` |
| `$021C` | 1 | HDMA enable shadow (`$E0` in play) | `80:E564`, `80:83D2` |
| `$022E` | 2 | first BG1 field tile (`$03F2 − count`) | `80:AFBE`, `80:AF2C` |
| `$0230` | 2 | top of actor tiles (must be < `$022E`) | `81:EDCD`, `80:873D` |
| `$0238/$023A` | 2+2 | CGRAM upload first colour / count | `82:862E`, `80:837E` |
| `$0B80-$0B97` | | HDMA ch.6 table (`$212C` per line) | `80:E50D`, `80:E6B8` |
| `$0B98-$0BAC` | | HDMA ch.7 table (BG3 scroll) | `80:E51C`, `80:E694` |
| `$0BC0` | 1 | brightness written by the IRQ | `80:E655`, `80:E66D` |
| `$7E:2000-3FFF` | 4096×2 | BG1 tilemap, 64×64 words | `80:AEBE`, `80:AFCD`, `80:B21A` |
| `$7E:5200-53FF` | | CGRAM shadow | `80:8A8B` |
| `$7E:5400` | 2 | field tile count | `80:AFBA` |
| `$7E:5402-5501` | 256 | tile selection mask | `80:AF3C` |
| `$7E:5502-5507` | 6 | palette selectors (then tile chunk buffer `$5502-$5601`) | `80:AEEE`, `80:AF5F` |
| `$7E:5600-57DF` | | 15 theme palettes | `80:AEFC` |
