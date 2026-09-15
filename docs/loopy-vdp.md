# Casio Loopy VDP: what the renderer has to work with

The limits that decide `docs/video-design.md`. Sources: LoopyMSE
`src/video/render.cpp` and `video.h` (behaviour), and the real-hardware
measurements recorded by LoopyPuzzleBobble (`docs/vram.md`, `docs/perf.md`),
which LoopyMSE does not model. Where the two disagree, hardware wins.

## Memory

| Area | Size | Notes |
|------|------|-------|
| Bitmap VRAM | `$20000` (128 KB) | 8bpp: 256x512 (shared) or two 256x256 halves; 4bpp: 512x256 / 256x512 / 512x512 |
| Tile VRAM | `$10000` (64 KB) | BG maps first, then char data (`render.cpp` `get_tilemap_info`) |
| OAM | 128 entries x 4 bytes | |
| Palette | 256 entries, RGB555 | index 0 of every layer is transparent |

## BG layers (two)

- **Map size** (shared by both layers): 64x64, 64x32, 32x64 or 32x32 cells;
  maps split (one per layer) or shared. The map area is
  `w x h x 2` bytes per map, so split 64x64 uses 16 KB of tile VRAM before
  any char data.
- **Tile size per layer**: 8, 16, 32 or 64 px; a larger tile addresses
  its 8x8 cells as `N + col + row*8` (the "quad rule").
- **Wrap**: the view wraps at `cells x tile size` (`render.cpp:146-147`),
  so with 8x8 tiles the largest wrap is 512x512 px.
- **Cell descriptor** (16 bits): tile index 11 bits (2048), screen select 1
  bit, palslot 2 bits, X flip, Y flip (`render.cpp:155-159`).
- **Colour**: 4bpp cells (32 bytes) take their high nibble from the layer's
  palslot → one of 16 palette banks (`bg_palsel`, 4 bits per slot), so
  **a layer can use at most 4 of the 16 banks at once**. BG0 alone may be
  **8bpp** (64 bytes a cell), each pixel a full palette index — no
  palslot limit, double the memory.
- **Budget**: with split 64x64 maps, 48 KB remain for char data: 1536 4bpp
  cells, or 768 8bpp cells, shared with OBJ chars.

## OBJ

- 128 entries; sizes 8x8, 16x16, 16x32, 32x32; 9-bit X, 9-bit Y; palslot 2
  bits (4 banks per engine), flips; 8-bit tile index plus a per-engine
  offset of `n x 256` cells.
- Two engines split by OAM id (`OBJ_CTRL` id offset).
- **Real hardware: about 128 sprite pixels per scanline**, shared by both
  engines in OAM id order, counted by Y coverage before X culling
  (LoopyPuzzleBobble `docs/vram.md`). LoopyMSE draws every sprite, so an
  overflow is invisible there and must be counted in software.
- Parked sprites must be off-screen in Y too (`0x00F00180`).

## Bitmap layers (four)

- Share bitmap VRAM; per layer: screen position, size, scroll, clip, and a
  4-bit bank for 4bpp mode (`bitmap_palsel`).
- Writing bitmap VRAM costs CPU or DMA time on hardware (a 57 KB DMA copy
  measured 8.1 ms), so a full-screen redraw every frame is not affordable;
  small dirty areas are.

## Priority and blending

- Fixed order with three switches (`render.cpp` `draw_layers`): OBJ0 at one
  of four depths, BG0 below or above the bitmaps, bitmap pairs swapped.
  BG1 is always the lowest layer.
- **No per-tile priority bit.** A SNES tile drawn in front of sprites by its
  priority bit has to be moved to a layer above OBJ.
- Two "screens" (A/B) with add, subtract or half-add, or plain overlay
  (`draw_color_math`, `draw_screen_overlay`); each layer pixel goes to
  screen A or B by its cell's screen bit / layer mode. There is no window
  masking and no HDMA; a mid-frame change needs IRQ0 on a scanline
  compare.

## CPU side

- Register, palette and OAM writes during active display glitch on hardware
  (LoopyPuzzleBobble `platform/lp_video.h`); everything is staged in RAM and
  published after `bios_vsync`.
- Work RAM is 512 KB; code in cartridge ROM costs three bus cycles an
  opcode against one in RAM (`LP_RAMFUNC`).
