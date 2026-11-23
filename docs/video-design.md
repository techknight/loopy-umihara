# Video design

How the original uses the SNES video hardware, measured, and how the port
shows the same picture on the Casio Loopy VDP (`docs/loopy-vdp.md`).
Addresses are SNES `BB:AAAA`, read from `build/gfx.lst` / `build/um.lst`.
Emulator results are marked **verified** (Mesen 2, script named) and only
confirm what the code says (`docs/methodology.md`). Tools and scripts:

| Tool | Purpose |
|------|---------|
| `tools/video_bg1prio.py` | BG1 priority-bit census of all 49 field records, from the ROM; isolated high-priority renders |
| `mesen/video_frames.lua` | per-frame OAM, HDMA tables, brightness, V-IRQ line, VRAM/CGRAM write counts, NMI upload requests; VRAM/CGRAM dumps (natural demo, `DEMO=0`, `DEMO=1`) |
| `tools/video_frames.py` | sprite counts, sprite pixels per scanline, priorities, palettes, upload bytes per frame |
| `tools/video_overlap.py` | which priority relations are visible (sprites under high tiles, under the HUD, ...) |
| `tools/video_layers.py` | renders the play screen layer by layer from a dump and compares with a screenshot |
| `mesen/video_sync.lua` | frame-exact IRQ and OAM-address hooks; dumps and screenshots around one frame |
| `mesen/video_screens.lua` | boot, title, game over (`MODE=gameover`) and ending (`MODE=ending`) PPU state, OAM, screenshots |
| `mesen/video_keys.lua`, `mesen/video_screenbuf.lua` | Mesen API probes (state key names; screen buffer timing) |

Outputs live outside the repository: `ref/video/`, `screenshots/video/`.

Demo runs used below: **natural** (field `$27`, 1109 playback frames),
**demo 0** (field `$00`, 2046), **demo 1** (field `$03`, 3862).

## 1. The frame and the PPU set-up during play

- 256x224, mode 1 with the BG3 priority bit (`$2105=$29`, register table
  `80:8464` via `80:84B4`). The Loopy's 224-line mode (`MODE` bit 1 clear,
  LoopyMSE `video.cpp` `visible_scanlines = $E0`) has the same size: no
  scaling, no letterbox.
- Front to back in mode 1 with that bit: BG3 priority 1, OBJ 3, BG1 priority
  1, BG2 priority 1, OBJ 2, BG1 priority 0, BG2 priority 0, OBJ 1, OBJ 0,
  BG3 priority 0, backdrop. Play uses only: **BG3-hi (HUD, wave row) > OBJ 3
  > BG1-hi > OBJ 2 > BG1-lo > BG2 (picture) > backdrop** (measured below:
  sprites use priorities 2 and 3 only, BG2 has no priority bits, BG3 cells
  all have it).
- Upload path: NMI `80:81AC` (table in `docs/disasm.md`); scroll `80:83AE`;
  the V-IRQ `80:8433` changes brightness mid-frame (section 6).

**Verified render model** (`tools/video_layers.py ../ref/video/sync 360
--state 359`, against the Mesen screenshot taken at d=360): every pixel of
lines 0-206 equal (53192/57344 in total; the rest are the darkened lines
below the water line, section 6). The model: BG1 layout of section 2, BG2
bands of section 3, BG3 windows of section 4, OBJ Y as the picture row,
BG rows at `V + 1 + y`. Mesen's screenshots show the frame *before* the one
logged at `endFrame` (the state of d=359 matches the capture at d=360, the
state of d=360 only 81.5%): frame-exact picture comparisons against Mesen
must use the previous frame's state.

## 2. BG1: the field

### Map in VRAM (resolves the open question in `docs/gfx.md`)

`$2107=$41`: 64 columns x 32 rows at word `$4000` (Mesen: `doubleWidth`,
not `doubleHeight`). `80:B1EB` computes `$80 = ((($0212-16) & $1F8) << 2) &
$3E0` = 32 x (field row mod 32) and writes columns 0-31 of that ring row at
`$4000 + $80`, columns 32-63 at `$4400 + $80` (`80:B20E-B244`), stepping
`$80` by `$20` a row. So a map cell is

    word = $4000 + (col >= 32 ? $400 : 0) + 32 * (row & 31) + (col & 31)

**Verified**: the VRAM dump matches the ROM field words at that layout for
2048/2048 visible cells; rendering BG1 with it matches the screenshot for
97.5% of opaque BG1 pixels, against 6% for a 64-words-a-row reading. The
ring is 512x256 px, so the 224-line view never shows a wrapped row twice.
During scrolling the NMI queue (`80:83EC`) rewrites cells: 128 bytes (one
64-word row) in the frames that cross a tile row (below).

### Priority bit census (`tools/video_bg1prio.py`, all 49 records)

Tilemap words: bits 0-9 tile, 10-12 palette, 13 priority, 14/15 flips
(`docs/fields.md`). Counts on non-empty tiles:

- Priority cells in **44 of 49** fields; none in `$26 $2D $30 $3E $3F`.
  Per field 2-495 cells (max field `$06`: 495 cells, 217 tile patterns).
  Typical: 40-250 cells, 10-50 patterns.
- High and low cells share few tile numbers: at most 30 (field `$0F`).
- **Palettes, low cells**: 5-6 of the 6 field palettes (CGRAM 2-7) in 43
  fields (max 6, e.g. field `$00`: `{2:104, 3:237, 4:657, 5:396, 6:175,
  7:64}` cells).
- **Palettes, high cells**: 1-4 in 48 fields; **5 in field `$06`**
  (`{2:10, 3:172, 4:101, 5:184, 7:28}`); its palette 2 (7 colours, 10 cells,
  4 patterns) is not a subset of any other palette's colours.
- Distinct (pattern up to flips, palette) pairs on low cells: max **523**
  (field `$16`), then 502 (`$2E`), 501 (`$00`).

What high-priority tiles are: foreground pieces the player passes behind:
railings, door frames, the fronts of blocks and ledges.
`screenshots/video/prio/prio_XX_hi.png` shows the high cells alone,
`prio_XX_mix.png` the low cells dimmed under full-brightness high cells;
`screenshots/video/layers/demo0_d400_{composite,bg1hi,obj2}.png` shows the
player walking behind a railing in demo 0.

**Visible effect** (`tools/video_overlap.py`, sprite rectangles, an upper
bound): priority-2 sprite pixels under opaque high-priority field pixels in
4.2% (natural), **58.4%** (demo 0) and 5.0% (demo 1) of frames. The
high-priority layer must be drawn above priority-2 sprites.

## 3. BG2: the background picture

- Characters: `$7000` bytes of 4bpp from `80:E45B[theme]` to VRAM word
  `$4800` (`80:E3A9`); BG2 chr base `$4000` (`$210B=$40`) makes that BG2
  tile `$80`. Map rows 25-31 of the 32x32 map at word `$3C00` (`$2108=$3C`),
  entries `$80 + 2k ...` (`80:E40D-E458`), 16x16 characters: `$2105` bit 5
  is BG2's character size (fullsnes, "SNES PPU BG Control", 2105h BGMODE:
  "5 BG2 Tile Size (0=8x8, 1=16x16)"), and a 16x16 character numbered N is
  N, N+1 over N+16, N+17 (fullsnes, "SNES PPU Video Memory (VRAM)", "16x16
  (and bigger) Tiles"; SNESdev wiki, Tilemaps: "adjacent tiles
  horizontally (+1) and vertically (+16, +17)"), which is what Mesen's
  `largeTiles` draws (docs/gfx.md, "BG2 picture"). Map rows 0-24 overlap
  BG1 field characters
  (`$3C00-$3F1F` = 4bpp tiles `$3C0-$3F1`) and hold garbage; they are never
  on screen.
- Palette 0 only (16 colours from `80:E47A`, `80:E3C1`); no priority bits.
  896 8x8 halves per theme, 699-896 distinct (`docs/fields.md`).
- **HDMA channel 5** (`80:E527-E536`, mode 3 to `$210F/$2110`, table
  `80:E568` in ROM, the same constant for every theme): 112 lines with
  H=`$0000`, V=`$018F`, then H=`$0100`, V=`$011F` to the bottom. Both bands
  show map rows 25-31 (y 400-511): **the left half of the 512x112 picture
  on lines 0-111 and the right half on lines 112-223.** Nothing else writes
  `$210F/$2110` during play, so the picture is **static on screen**: no
  parallax, no per-line scroll beyond the one band split. **Verified**: BG2
  pixels 38419/39566 equal in the render above (the misses are below the
  water line); BG2 covers 56814 of 57344 pixels, the backdrop shows through
  the rest.

## 4. BG3: HUD and wave row

- Map at word `$0400` (`$2109=$04`), 32x32, chr base 0, 2bpp. The map area
  (`$0800-$0FFF` bytes) is the same VRAM as 4bpp tiles `$40-$7F` (OBJ
  characters) and holds BG3's own character data: glyph tiles `$90-$9F`
  lie in map rows 8-9, wave tiles `$A8-$AB` in row 10. Only rows 11, 13 and
  15 are meant to be seen.
- Content (VRAM dumps, all three demos): row 11 = the wave row, 32 cells
  repeating tiles `$A8-$AB` (32 px period); row 13 = `SC`, score and time;
  row 15 = `HI` and high score. All cells palette 4 (CGRAM `$10-$13`, one
  4-colour palette), **priority bit set**. 20 glyph tiles in total; 583-584
  opaque HUD pixels. Digits are uploaded every frame by the NMI when
  `$0201` bit 4 is set (`80:8340-837B`): 6 words at `$05A7` (row 13 col 7,
  score), 4 at `$05B8` (row 13 col 24, time), 6 at `$05F6` (row 15 col 22,
  high score), 32 bytes a frame.
- **HDMA channel 6** (`$212C` per line, table `$0B80`): a fixed head copied
  from `80:E5A3` (19 bytes, `80:E50A-E514`): 64 lines `$13`, 16 lines `$17`,
  32 `$13`, 8 `$17`, 24 `$13`, 8 `$17`. BG3 is on **lines 64-79, 112-119 and
  144-151 on every frame**. These windows hide the OBJ-character garbage in
  the rest of the BG3 map. From `$0B8C` the water routine appends:
  - odd frames (`$0202` bit 0 set, `80:E64C`): `01 13 00`, no more BG3;
  - even frames (`80:E66A-E6E5`): `$13` down to 8 lines above the water
    line, up to 8 lines of `$17` (the wave row, clipped to lines >= 152),
    then `$13`.

  **Correction to `docs/gfx.md`**: odd frames do not hide the HUD. Only the
  wave row alternates. **Verified**: the logged `$0B80` tables of
  consecutive frames (`ref/video/*/frames.txt`) and the HUD in every
  screenshot.
- **HDMA channel 7** (`$2111/$2112`, table `$0B98` from `80:E5B6`, 21
  bytes): 112 lines V=`$1F` (lines 72-79 show row 13), 32 lines V=`-1` (row
  14, empty), 8 lines V=`-25` (lines 144-151 show row 15), then H=`$0BA8`,
  V=`$0BAA` to the bottom: `$0BA8 = $0210 - $0BB0`, `$0BAA = $5F - water
  line` (`80:E684-E694`), which puts row 11 on the 8 lines above the water
  line, scrolled with the camera less the water phase.

## 5. OBJ

- `$2101` is written only by the register table `80:8464` (`$00`): 8x8 and
  16x16 sprites, chr base 0. The NMI DMA-copies the 544-byte shadow `$1BE0`
  (`80:81C6-81E4`). The OAM builder allocates from entry 24
  (`$027C=$60`) upwards and from `$027E` downwards (`80:9036`), and hides
  the rest with Y=`$E0` (`80:9048-9064`). Entries 0-23 are fixed users
  (lure `$1BE0/$1BE4`, `80:B61C`; line dots, `$021E`; the player at 16-23).
- **Priority rotation**: `$0236 = ($027E & $1FC) >> 1` (`80:9066-906D`) is
  written with bit 15 to `$2102/3` (`80:83C7-83CD`), so the frontmost
  sprite is entry `$027E / 4`. The rule is the hardware's: fullsnes ("SNES
  Memory OAM Access (Sprite Attributes)", 2102h/2103h OAMADDL/OAMADDH):
  "15 OAM Priority Rotation (0=OBJ #0, 1=OBJ #N) (OBJ with highest
  priority)", "7-1 OBJ Number #N (for OBJ Priority)"; SNESdev wiki (PPU
  registers, OAMADDL/OAMADDH): bits 7-1 of `$2102` are the "OAM priority
  rotation index", and rotation "causes the highest priority sprite to be
  at the last OAMADD set before the visible picture". Here N = bits 7-1 of
  `$0236` = `($027E & $1FC) >> 2`. The write at `80:83CD` is the NMI's last
  to `$2102/3` (after the OAM DMA's `$2102 = 0` at `80:81C8`); the only
  other writer, `80:8A63` (`80:8A68`), runs in the scene init `80:87F6`
  (`80:8806`), in forced blank. The 85 rotated frames have not been checked
  in a render with overlapping sprites. **Verified**
  (`mesen/video_sync.lua`, 660 frames): `$8000` in 575 frames,
  `$80F2-$80FA` (front entries 121-125) in 85. The port must order sprites
  from that entry.

Per-frame census (`tools/video_frames.py`, `ref/video/frames_summary.txt`):

| | natural | demo 0 | demo 1 |
|---|---|---|---|
| sprites on screen, mean / max | 7.6 / 22 | 12.0 / 26 | 11.8 / 26 |
| sprite px on the worst line, p95 / max | 80 / 112 | 112 / 136 | 120 / **168** |
| frames with a line > 128 px | 0 | 13 (0.6%) | 99 (2.6%) |
| lines > 128 px, by total | | 46 at 129-144 | 420 at 129-144, 355 at 145-160, 12 at 161-176 |
| frames past the SNES 32-sprite / 34-tile line limits | 0 | 0 | 0 |
| priorities used (sprite-frames) | 2: 7806, 3: 636 | 2: 21147, 3: 3361 | 2: 41340, 3: 4392 |
| distinct OBJ palettes per frame, max | 2 | 4 | 4 |
| OBJ 8x8 cells in use per frame, max (prio 2 / prio 3) | 47 / 12 | 52 / 14 | 66 / 12 |
| highest OBJ tile number | `$19D` | `$11C` | `$122` |
| line-dot sprites `$021E`, max | 6 | 6 | 7 |

- No sprite with an on-screen Y is off-screen in X: the "Y-only" and
  "X-visible" pixel counts are identical in all runs.
- Priority 3 is the player (entries 16-23, tiles `$001 $003 $013 $021 $023
  $033`) in some frames, and in field `$00` also entries 112-127 (tiles
  `$10E-$111`). Priority-3 sprite pixels over opaque high-priority field
  pixels: 3.4% / 9.6% / 1.0% of frames. The player must stay above
  high-priority tiles then.
- Sprites under opaque HUD pixels: 17.3% / 35.7% / 43.3% of frames.
- The only overlap where OAM order and priority disagree (a priority-2
  sprite in front of a priority-3 sprite by OAM order): 2 frames, 233 px
  (demo 0).
- **Fishing line**: the dots are 8x8 sprites (`$021E`, `80:B611`,
  `80:BCB7`). The line's other graphics are written into OBJ characters by
  the NMI from `$00:1000` (`$0220/$0222`, `80:82E0-833D`: 4x16-byte steps to
  VRAM words `$0040/$0140/$0050/$0150`..., planes 0-1 only), up to 512 bytes
  a frame.
- Other OBJ character uploads (`80:81EC-82DD`): `$0226` 4x`$60` bytes to
  `$0010/$0110/$0210/$0310` (player frames, from `$8F:v` or `$7E:6000`),
  `$0228`/`$022A` 2x`$40`, `$022C` `$20`.

**Game over** (`82:DC3A`, 2402 frames): up to 68 sprites, worst line 128 px,
never over. **Ending** (`80:8618`): in the first 2402 frames, up to 42
sprites, and the credits put **144-160 px on a line in 900 of them**
(`ref/video/screens_*_oam.txt`). That run ends before the busiest part:
the credits counter `$0270` steps every second frame from `82:CFE0` up
to `$0D78` (about 6900 frames), and at `$0270 = $0779` (about 3830
frames after the credits start) the line
table `82:D4CA` puts 56 characters on screen, one sprite each (56 seen
in Mesen; docs/disasm.md "Credits"). The worst line there is not
measured.

## 6. The water effect

- Every play frame `80:E65C` flips `$0202` bit 0. Odd frames: `$0BC0 = $0A`.
  Even frames: `$0BC0 = 8`, and `$4209 = $0BB2 - $0212` (the water line on
  screen) or `$0106` if that is >= `$DF` (`80:E66A-E681`).
- The NMI ends with `$4200 = $A1` (NMI, V-IRQ) and `$2100 = $0F`
  (`80:83D8-83EB`). The V-IRQ (`80:8433`) acknowledges, disables itself
  (`$4200=$81`), waits until the H counter reaches 256 by polling `$2137`
  and `$213C` (`80:8444-8451`), then writes `$2100 <- $0BC0`
  (`80:8453-8456`).
- `$4209` is written only on even frames but stays armed, so both frames
  fire at the same line. The result: **lines above the water line at
  brightness 15; from the water line to the bottom brightness alternates
  8 and 10 every frame** (about 53% / 67%, a 30 Hz shimmer averaging 60%).
  Together with the 30 Hz wave row (section 4) this is the whole water
  look; there is no colour math.
- **Verified** (`mesen/video_sync.lua` exec hook on `80:8456`): 457 writes,
  each on exactly the V-IRQ line at H=288, values `$08`/`$0A` alternating
  with no gaps. The IRQ does not fire when the water is below the screen
  (V-IRQ line 262 in 652 of 1109 natural-demo frames). V-IRQ lines seen:
  192-222. The screenshot rows below the line are at about 0.49 of full
  brightness.

## 7. Other screens

| Screen | Code | PPU use (code; **verified** state in `ref/video/screens_*.txt`) |
|--------|------|-----------------------------------------------------------------|
| Boot logo | `82:D9BD`, table `82:D996` | mode 1, BG1 only (`$212C=$01`), BG1 scroll `$FFC4/$FFA8`, CGRAM from `97:E640` inverted (`82:DA37`); shown 240 frames, the last 15 fading `$2100` from 15 to 1 (`82:DA8A-DA96`: written only while the frame count Y is below 16) |
| Title | `80:EBC6` | mode 1, `$212C=$07` (BG1-3, no OBJ, `80:EBF6`), HDMA channel 5 only (`$021C=$20`, `80:EBE1`), BG2 16x16 characters, 32 colours from `80:EF01` |
| Replay menu | `82:AB2A-AD5A` (entries `82:AB17/AB1E/AB25`; the attract demo selection `82:AA9A` does not set up this screen) | HDMA channel 6 from `80:E595` (80 lines `$13`, 64 `$17`, rest `$13`) or `80:E59C` (104/64/rest): one BG3 text band; `$2109` `0 -> $04` (`82:AC26`, `82:AD31`); `$0BC0=$0F` |
| Pre-play sequence | `82:CAA4` | `$212C=$11` (BG1+OBJ, `82:CC79`), HDMA off (`82:CC6E`), HDMA 6/7 re-pointed (`82:CD21-CD3A`) |
| Game over | `82:DC3A` | main `$06` (BG2, BG3), sub `$10` (OBJ), `$2130=$02`, `$2131=$02`, `$2132=$E0`: **sub-screen OBJ added to BG2 only** (a white spotlight over the lattice picture; BG3 sketch and おわり text unblended); HDMA channel 5 only; `$2130` cleared at `82:DCD2`. Measured: main 6, sub 16, colour math on BG2, add |
| Ending | `80:8618-86F9` | the play screen continues: water routine while `$0272 != 0` (240 frames), then `$212C=$13` (`80:8653`), `$021C=$20` (`80:86A3`); from then on `80:E65C`, the only routine that turns `$0BB2` into the IRQ line `$4209`, is no longer called (`80:8649-8656`), so `$0BB2=$200` (`80:86A8`) moves nothing and the IRQ keeps darkening below the last water line (`$2100=$08` at line 208 in 499 of 500 frames in Mesen) through the credits; staff credits as sprites (BG3 off); ends in the game-over screen (`80:86F9 -> 80:85B8`). Measured: main `$13` throughout. The port draws no water darkening anywhere (DIFFERENCES.md, the water) |

Forced blank covers every set-up (`80:8A2B`), so full uploads never happen
on screen.

## 8. Upload volume per frame (for the port's CPU cost)

`um_ppu.vram_writes` counts bytes written through `$2118/$2119`. The same
count in Mesen (write callbacks) during play:

| bytes a frame | natural | demo 0 | demo 1 |
|---|---|---|---|
| VRAM, mean / p50 / p95 / max | 164 / 32 / 544 / 992 | 155 / 32 / 544 / 864 | 160 / 32 / 544 / 1120 |
| ... BG1 map (queue, `$4000-$47FF`), max | 128 | 128 | 128 |
| ... BG3 map (queue), max | 64 | 64 | 64 |
| ... OBJ chr, queue / `$0226-$022C` / line `$0220` | 384 / 384+128+128+32 / 448 | 384 / ... / 448 | 384 / ... / 512 |
| ... HUD digits (`$0201` bit 4) | 32 | 32 | 32 |
| CGRAM (`$2122`), max | 0 | 12 (colour cycling `82:85EE`) | 0 |
| OAM | 544 every frame | | |

The NMI request words decoded from WRAM give the same totals within 3%.

## 9. Proposed Loopy mapping for the play screen

Implemented in `platform/lp_snesvid.c` (2026-09-15). The layer table at
the top of that file is the mapping as built; how it was checked and what
it costs are in `docs/port-design.md` ("Loopy renderer").

### The idea: two priority stacks and the screen overlay

The Loopy draws its layers in a fixed order (LoopyMSE `render.cpp`
`draw_layers`). Each layer's pixels go to screen A or B: per cell for BG
(descriptor bit 11), per engine for OBJ, per pair for bitmaps
(`LAYER_CTRL`). With `BLEND` = 4, screen B is overlaid on screen A
(`draw_screen_overlay`). That gives two stacks, and **the per-cell screen
bit replaces the SNES priority bit**:

| SNES (back to front) | Loopy layer | Screen | Format |
|---|---|---|---|
| backdrop (CGRAM 0) | `BACKDROP_A` | A | |
| BG2 picture | bitmap 0 (low pair) | A | 8bpp, drawn once per field |
| BG1 priority 0 | **BG0** | A (cell bit 11 = 0) | 8bpp 8x8 chars |
| OBJ priority 2 | **OBJ1** | A | 4bpp |
| BG1 priority 1 | **BG1** | B (cell bit 11 = 1) | 4bpp 8x8 chars, 4 palslots |
| OBJ priority 3 | **OBJ0** (position 2) | B | 4bpp |
| BG3 HUD + wave row | bitmaps 2 + 3 (high pair) | B | 8bpp |

Draw order with `SCREENPRIO` bitmap-prio = 1, BG0-prio = 1, OBJ0 at 2:
OBJ0@3 (unused), BG1, **OBJ0@2**, bitmaps 1/0, OBJ0@1, bitmaps 3/2, BG0,
OBJ1, OBJ0@0. Screen A therefore stacks picture < BG0 < OBJ1, screen B
stacks BG1 < OBJ0 < HUD bitmaps, and B covers A. The result is exactly the
SNES order of section 1 for everything play uses.

Register configuration (field names from `include/loopy/vdp.h` and
LoopyMSE `video.cpp`):

- `BG_CTRL`: split maps, map size 64x32 (bits 1-2 = 1), BG0 8bpp (bit 3),
  both tile sizes 8 px.
- `BG_SCROLL`: BG0 and BG1 both (`$0210`, `$0212`) as uploaded by `80:83AE`
  (the Loopy wraps at 512x256, the SNES ring's size).
- `BG_SUBPAL[1]`: the field's up to four high-priority palettes -> banks
  2-7. BG0 is 8bpp and needs none.
- `OBJ_CTRL`: id offset = number of priority-2 sprites this frame; OBJ1 tile
  window 5 (cells 1280-1535), OBJ0 window 6 (1536-1791). `OBJ_SUBPAL[n]`: up
  to 4 OBJ palettes -> banks 8-15, per frame.
- `LAYER_CTRL`: BG0, BG1, bitmaps 0/2/3, OBJ0, OBJ1 on; pair 0 -> A, pair
  1 -> B, OBJ0 -> B, OBJ1 -> A.
- `SCREENPRIO`: `prio_mode` = 1 | 2 | (2 << 2), outputs A and B on.
- `BLEND` = 4. `BACKDROP_A` = CGRAM colour 0. `BM_CTRL` = 0 (8bpp, two
  256x256 halves).

### Palette: 1:1 with CGRAM

The Loopy's 256 RGB555 entries take SNES CGRAM entry for entry (BGR555 ->
RGB555 bit swap). Banks 0-7 are the BG palettes (2bpp BG3 at `$10-$13`,
picture 0-15, field `$20-$7F`), banks 8-15 the OBJ palettes. 8bpp layers
(BG0 chars, bitmaps) store the SNES index `p*16+c` directly, so the six
field palettes on the low layer need no palslots. 4bpp layers point their
palslots at the banks. Index 0 is transparent in every SNES palette as it
is on the Loopy, and colour 0's role as backdrop moves to `BACKDROP_A`.
Palette cycling (`82:85EE`, 6 colours) and any CGRAM upload become staged
palette writes published in vblank. **16 banks, all in use, no copies
spare.**

### Tile VRAM (64 KB)

| Bytes | Contents | Size |
|---|---|---|
| `$0000-$0FFF` | BG0 map, 64x32 | 4 KB |
| `$1000-$1FFF` | BG1 map, 64x32 | 4 KB |
| 4bpp cells 0-1047 (`$2000-$A2FF`) | BG0 8bpp chars 0-523: cell 0 empty, then the field's low (pattern, palette) pairs, flips in the descriptor | max 524x64 = 33.5 KB (field `$16`: 523 + 1) |
| cells 1048-1279 | BG1 4bpp chars: cell 1048 empty, then the high patterns | max 218x32 = 7 KB (field `$06`: 217 + 1) |
| cells 1280-1535 | OBJ1 window (priority-2 sprites) | 8 KB |
| cells 1536-1791 | OBJ0 window (priority-3 sprites) | 8 KB |

- **Headroom**: field `$16` uses all 524 8bpp cells, exactly the capacity.
  A tighter pack (moving BG1's region down to 1280-218 = 1062 gives 531)
  or folding pairs whose colours are equal leaves a margin. Either is
  decided when the loader is written.
- BG2 costs no tile VRAM (bitmap), and neither does BG3 (bitmap).
- OBJ needs at most 66 8x8 cells a frame (priority 2) and 14 (priority 3),
  so the 256-cell windows are generous. A 16x16 sprite must use cells N,
  N+1, N+8, N+9 on the Loopy (quad rule, `docs/loopy-vdp.md`) against the
  SNES's t, t+1, t+16, t+17. OBJ characters are therefore a cache keyed by
  the SNES start tile and size, re-copied when a SNES VRAM write touches
  one of its tiles.
- Char tables are built at field load from SNES VRAM tiles
  `$022E-$03F1` (`80:AF38`) and the WRAM tilemap. The SNES does this in
  forced blank (`80:8A2B`), and so does the port.

### Renderer, per frame (reads `um_ppu` after the translated NMI)

1. **BG1 map writes** (`um_ppu.vram` words `$4000-$47FF` written this
   frame): convert each word with the section 2 layout to a Loopy cell
   (row = `(addr-$4000)>>5 & 31`, col = `32*(addr>=$4400) + (addr & 31)`).
   Look up the (tile, palette) -> char table. Low: BG0 cell = char | flips,
   BG1 cell = empty. High: BG0 empty, BG1 = char | palslot | flips |
   screen B. Staged, dirty rows published in vblank.
2. **OBJ**: walk the 128 entries from the rotation start
   (`($0236 >> 1) & $7F`, i.e. the `$2102` value), skip hidden sprites, and
   split by priority (2 -> ids 0.., 3 -> after them; `OBJ_CTRL` offset =
   count of priority 2). Translate X (9-bit), Y, size (8x8 / 16x16), flips,
   palette -> palslot (per-engine table of <= 4 palettes, never exceeded in
   the demos; a 5th takes slot 0), tile -> cache cell. Park unused ids at
   `$00F00180`. Real play does exceed it (2026-11-16): over TASVideos
   movie 2823M's 45000 frames 1392 need a 5th palette in one engine
   (fields $02, $08, $0B, $0D, $10, $32, $37, $3E; the field $3E crab boss
   is drawn in the wrong colours), and they are exactly the frames where
   the picture differs from the reference renderer: `umhost-vid vidcmp`
   with the movie's schedule finds 1309 differing, every one of them with
   such a fallback (`palette fallbacks:` line), and no other frame
   differs. Where it changes no pixel, a palette's sprites that found no
   slot now go to the other engine (`ObjMoves`): the engines differ only
   in standing under or over BG1's high cells and each other, so a group
   that covers no high cell (screen pixel (x, y) shows map pixel
   (x + h0, y + v0 + 1), as the layer is scrolled) and overlaps other
   sprites only where the SNES's order (earlier in OAM on top) comes out
   the same shows the same in either. Over the movie that moves 11843
   sprites and takes the differing frames from 1309 to 447, every one
   still a frame with a slot-0 fallback, and no frame that matched before
   differs now (`vidcmp` prints why the rest stay: 116 groups over a high
   cell, 387 overlapping in the wrong order). For those the slot comes
   from elsewhere (2026-11-17): another palette's sprites in the full
   engine that can all go to the other engine by the same test go, and
   the stuck palette takes their slot, its sprites keeping their places
   (`ObjGroupFree`; an entry's slot is bits 12-13, so the sprites are
   re-slotted where they stand). Over the movie that moves 2791 more
   sprites and leaves no frame differing: all 45000 exact, one frame
   still with a fallback that changes no pixel. Every frame
   pays one byte a visible sprite for this (its OAM index); the boxes are
   worked out from OAM only in a frame with a sprite left over. Recording
   every box every frame had cost 0.26 ms of picture time a game frame
   (console-priced over the movie: 7.30 -> 7.04 ms, play 1.884 -> 1.876
   fields a game frame).
3. **OBJ character writes** (VRAM bytes below `$4000` written this frame:
   player frames, fishing-line tiles): mark the cache entries that use those
   tiles dirty; re-copy on use.
4. **HUD / wave row**: BG3 map or glyph writes in rows 11, 13-15 (and the
   `$0201` bit-4 digit uploads): redraw the changed 8x8 cells into bitmap
   half 1. Bitmap 2 shows lines 64-151 (HUD); bitmap 3 is the wave strip:
   a 256-px copy of row 11 (a whole number of 32-px periods), `BM_SCREENY`
   = water line - 8, height clipped to lines >= 152, `BM_SCROLLX` =
   `$0BA8`, enabled only on frames whose `$0B8C` table has the `$17` entry.
   Both come from the HDMA tables in WRAM, so the flicker is the SNES's.
5. **Scanline budget** (real hardware ~128 sprite px a line, by OAM id):
   count per line while translating, applying whichever overflow policy the
   owner picks (decision V2).
6. **Palette**: stage the entries that changed.

### CPU cost estimate

These are estimates to profile, not measurements on the console:

- BG1 map: <= 64 words a frame (128 bytes) x ~20 SH-1 instructions (read,
  table lookup, two staged cell writes) = ~1,300 instructions; 0 on most
  frames (p50 = 0).
- OAM: 128 entries x ~10 instructions to skip or ~40 to translate, for
  <= 26 visible sprites = ~2,300. Line budget: <= 26 x 16 lines of adds =
  ~400.
- OBJ chr: mean 160, max ~1,100 bytes a frame re-copied as whole cells,
  ~2-3 instructions a byte = ~3,000 worst case. Uploads with `$0226` bit 15
  set are skipped by the NMI, and the p50 total is 32 bytes.
- HUD: 32 bytes of digit words a frame; compare first, and redraw only
  changed cells (the time changes once a second): 64 px x ~3 = ~200 per
  cell.
- Vblank publish: dirty map rows (<= 2 rows x 2 layers = 512 bytes), OAM
  512 bytes, palette bank on change, ~12 register words. This is below
  LoopyPuzzleBobble's measured worst case (2 KB of map rows, palette and
  OAM inside the blank, `docs/vram.md` there).
- Field load, in forced blank: <= 41 KB of chars, 57 KB picture bitmap and
  8 KB maps. At the measured DMA rate (57 KB in 8.1 ms) that is ~15 ms,
  once.

Total per play frame: well under 10,000 SH-1 instructions beside the
translated game (7,982 65816 instructions a frame on average,
`docs/port-design.md`).

## 10. Candidate `DIFFERENCES.md` entries

1. **Water brightness.** Original: from the water line down, `$2100`
   alternates 8/10 every frame (`80:E65C`, `80:E66A-E681`, IRQ `80:8433`).
   The Loopy has no master brightness. The overlay mode (`BLEND` = 4) that
   carries the priorities excludes colour math, and palette writes during
   active display glitch on hardware (`docs/loopy-vdp.md`). **Decided (V1,
   2026-09-16, owner):** the water region is not darkened, and the wave row
   is drawn every frame rather than strobing — a band shown on alternate
   frames reads as a half-transparent wash rather than as a water surface
   (`lp_snesvid_wave_steady`, `DIFFERENCES.md` row 2).
2. **Sprite scanline overflow.** Original: up to 168 sprite px on a line in
   play (demo 1, 99 of 3862 frames > 128) and 160 in the ending credits
   (900 of 2402 frames). The SNES never drops (0 frames past its limits).
   On hardware the Loopy stops fetching after ~128 px. Default: sprites
   late in id order vanish on those lines. Policy: decision V2.
3. **Priority-2 sprite in front of a priority-3 sprite by OAM order.** SNES
   picks the frontmost sprite by OAM order, then tests its priority. The
   port keeps priority 3 on the upper stack. Seen in 2 frames (233 px),
   demo 0.
4. **Field `$06` high-priority palettes.** 5 palettes on high cells;
   BG1's 4 palslots take 4. The 10 cells of palette 2 (4 patterns) go on
   the low layer (drawn behind sprites) or are recoloured into another
   bank. Decision V3. All 48 other fields fit.
5. **Game-over spotlight** (`82:DC3A`): the SNES adds the OBJ sub-screen to
   BG2 only. Loopy blending (`BLEND` 0) adds screen B to every screen-A
   pixel, so the BG3 sketch and おわり text inside the spotlight would be
   brightened too. Decision V4.

Not differences (reproduced exactly): BG1 64x32 ring and scroll; BG2 band
split; HUD windows; OAM priority rotation; 8x8/16x16 sprites; all 256
colours and palette cycling; 224 lines. (The wave row's 30 Hz flicker is
reproduced exactly only with `UM_WAVE_STEADY=0`, which is what the host
comparison uses; the cartridge draws it every frame — `DIFFERENCES.md`
row 2.)

## 11. Decisions for the project owner

- **V1 - water. DECIDED 2026-09-16 by the owner: (a), and stop the
  strobe.** No darkening: the Loopy has no master brightness, the overlay
  blend that carries the priorities excludes colour math, and a mid-frame
  palette copy glitches on hardware. The wave row is drawn every frame
  (`lp_snesvid_wave_steady`) rather than on even frames only, because a
  band strobing at 30 Hz reads as half-transparent water instead of a
  surface. The IRQ0 half-add (b) and palette-copy (c) options are dropped
  rather than parked: neither is wanted now, and both needed a hardware
  test first.
- **V2 - sprite overflow.** (a) Let the hardware drop (ids follow SNES OAM
  priority, so the back-most sprites go first; priority-2 sprites precede
  the priority-3 player in id order). (b) Alternate which sprites are
  dropped on over-budget lines every frame (30 Hz flicker, as many SNES
  games do). (c) For the ending only, draw the credit sprites into the HUD
  bitmap pair, which is free because BG3 is off. The real budget (128 px
  or ~4 cells) should be confirmed on the console first.
  **DECIDED 2026-11-22: (a)**; nothing was seen missing in the demos on
  the console. (c) for the credits if they lose letters on the autoplay
  ROM (`DIFFERENCES.md` row 4).
- **V3 - field `$06`** palette 2 high cells: behind sprites, or recoloured.
  **DECIDED 2026-11-22: behind sprites**, as built (row 5).
- **V4 - game-over spotlight**: accept the brightened sketch/text, or build
  the spotlight into a bitmap (the circle and lattice are known when the
  screen is set up). **2026-11-22: accepted for now**; look at the
  screen after the credits on the autoplay ROM, and build the bitmap only
  if it looks wrong. **Same day, open again:** autoplay4 in the emulator
  shows that the port draws no spotlight at all (only the main screen is
  rendered; the reference renderer has no colour math either), so the
  lattice stays dark around a barely visible sketch, where Mesen shows a
  white disc (`screenshots/video/screens_gameover/f03300.png` against
  `ref/conlog/model-autoplay4/shots/frame_059250.png`).
  **DECIDED 2026-11-22: the bitmap, and built.** The reference renderer
  now does colour math (`ppu_render.c` `Math`: add or subtract, half, the
  sub screen or the fixed colour from `$2132`; windows not modelled, and
  this game opens none for it). Against Mesen's shot of the same screen it
  differs only inside the sketch, whose animation phase differs (365
  pixels, all in x 93-168, y 70-140). The cartridge (`lp_snesvid.c`, "the
  spotlight") draws the light into bitmap 0 as BG2 is drawn: a BG2 pixel
  under a sub-screen sprite pixel becomes palette entry 128 + k, slot k the
  saturated sum of the two CGRAM colours (78 pairs, 57 colours on this
  screen); entries 128-255 are the SNES sprite palettes, unseen while no
  line's main screen has OBJ. `vidcmp` over the movie: 45000 of 45000
  frames exact, the 540 lit ones included.
- **V5 - which sprites win the budget.** The mapping gives priority-2
  sprites (OBJ1, lower ids) the budget before the priority-3 player.
  Swapping the engines would favour the player but draw it over the HUD
  (sprites are under HUD pixels in 17-43% of frames).
  **DECIDED 2026-11-22: as built** (row 6). V6, the layer orders the
  mapping cannot express, was accepted the same day: list them if a
  screen ever shows one.

## Open questions

- Loopy hardware: the per-line sprite budget, IRQ0 vertical compare, and
  whether `BLEND` / bitmap register writes mid-frame are clean.
