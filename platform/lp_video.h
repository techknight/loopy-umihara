// Shanghai: Triple Threat for the Casio Loopy
// Copyright (C) 2026 Derek Quenneville
// SPDX-License-Identifier: GPL-2.0-or-later
//
// Video backend interface: BG tile layers, OBJ sprites, palette -- all staged
// in RAM and published to the VDP inside vertical blanking.
//
// Layers as used:
//   BM0  8bpp bitmap                  - everything: the field, HUD, launcher,
//                                       crews, cards and effects are composed
//                                       into this framebuffer over a cached
//                                       playfield image
//   BG1   8x8 4bpp tiles, 32x32 map   - the playfield border cells; the
//                                       ending's chest and grass
//   BG0   8x8 4bpp tiles, 32x32 map   - the ending's starfield, scrolled by
//                                       its register (perf.md pass 15)
//   OBJ  4bpp sprites                 - the ending's chest scene only: its
//                                       sparkles, characters and letters
//                                       (perf.md pass 14). The real hardware's
//                                       per-scanline budget (128 sprite pixels,
//                                       evaluated by Y before X) cannot carry
//                                       the launcher (pass 11), so the OAM is
//                                       parked everywhere else
//

#ifndef __LP_VIDEO_H__
#define __LP_VIDEO_H__

#include <stdint.h>
// Copy n bytes between two buffers that are equally aligned modulo
// four (a byte loop otherwise): head bytes to a longword boundary, four
// longwords a step, then the tail. Every copy loop in the port goes
// through this, and BLITTEST checks it against a byte loop.
//
// Pass 20 tried eight loads before eight stores here, on the theory
// that work RAM in RAS-down page mode (DCR 5D00) pays a row change on
// every access of a load-store-load-store copy between buffers 57 KB
// apart. The console measured it SLOWER over the same 1152 frames
// (clear 3.4 ms against 2.9 plain, launcher 3.4 against 3.0):
// an access to work RAM costs about two bus cycles
// whichever row it lands on, and the order of them buys nothing. So
// this loop stays plain, and the way to a cheaper copy is fewer bytes.
static inline __attribute__((always_inline)) void
LP_CopyEq(uint8_t *d, const uint8_t *s, unsigned n)
{
	if ((((unsigned long) d ^ (unsigned long) s) & 3ul) == 0) {
		uint32_t *dw;
		const uint32_t *sw;

		while (n && ((unsigned long) d & 3ul)) {
			*d++ = *s++;
			--n;
		}
		dw = (uint32_t *) (void *) d;
		sw = (const uint32_t *) (const void *) s;
		while (n >= 16) {
			dw[0] = sw[0];
			dw[1] = sw[1];
			dw[2] = sw[2];
			dw[3] = sw[3];
			dw += 4;
			sw += 4;
			n -= 16;
		}
		while (n >= 4) {
			*dw++ = *sw++;
			n -= 4;
		}
		d = (uint8_t *) dw;
		s = (const uint8_t *) sw;
	}
	while (n--)
		*d++ = *s++;
}

#define LP_SCREEN_W 256
#define LP_SCREEN_H 224

// Both maps are 64x32 cells of 8px (Umihara Kawase: the SNES BG1 ring is
// 512x256, docs/video-design.md sec. 9), wrapping at 512x256 when scrolled.
#define LP_BG_COLS 64
#define LP_BG_ROWS 32

// Tile VRAM layout for BG_CTRL = split maps, 64x32:
//   words 0..2047     BG0 map
//   words 2048..4095  BG1 map
//   byte 8192 onward  char data (CHARBASE = 0): 4bpp cells of 32 bytes
//                     each (1792 of them), or for an 8bpp BG0 64 bytes
//                     each, char k over cells 2k and 2k+1
// A char "cell" is always 8x8; a 16x16 tile (a 16x16 OBJ sprite, or BG0
// were it set to 16px tiles) with index N is composed of cells N, N+1, N+8,
// N+9 (row stride of 8 cells, hardware-defined).
#define LP_CHAR_CELLS_MAX 1920

// Char-cell index of 16x16 tile number k when 16x16 tiles are packed four to
// a cell-row pair (cells 0..7 hold the top halves of tiles 0..3, cells 8..15
// their bottom halves, and so on). The ending's 16x16 OBJ sprites use it.
#define LP_TILE16_CELL(k) ((((unsigned) (k) & 3) * 2) + (((unsigned) (k) >> 2) * 16))

// 16-bit BG map cell descriptor. Bit 11 (screen select) stays 0: everything
// composites into screen A. Verified layout: LoopyMSE render.cpp draw_bg.
#define LP_BG_CELL(idx, palslot, xflip, yflip)                       \
	((uint16_t) (((idx) & 0x7FF) | (((palslot) & 3) << 12) |     \
	             (((xflip) & 1) << 14) | (((yflip) & 1) << 15)))
// Descriptor bit 11: the cell's pixels go to screen B instead of A.
#define LP_BG_CELL_SCREEN_B 0x0800u

// 32-bit OAM entry. X in 256..511 is off-screen. Verified layout: LoopyMSE
// render.cpp draw_obj.
#define LP_OBJ_8X8   0u
#define LP_OBJ_16X16 1u
#define LP_OBJ_16X32 2u
#define LP_OBJ_32X32 3u
#define LP_OAM_ENTRY(x, y, size, palslot, xflip, yflip, tile)                 \
	((uint32_t) (((x) & 0x1FF) | ((((uint32_t) (y) >> 8) & 1) << 9) |     \
	             (((size) & 3) << 10) | (((palslot) & 3) << 12) |         \
	             (((xflip) & 1) << 14) | (((yflip) & 1) << 15) |          \
	             (((uint32_t) (y) & 0xFF) << 16) |                        \
	             (((uint32_t) (tile) & 0xFF) << 24)))

// Park a sprite fully off-screen in both axes. X-only hiding still spends the
// per-scanline OBJ fetch budget on real hardware (Y is evaluated before X), so
// a parked sprite must be off-screen in Y too. From LoopyDOOM, hardware-
// verified: X=384, Y=240.
#define LP_OAM_HIDDEN ((uint32_t) 0x00F00180u)

void LP_VideoInit(void);

// Publish everything staged since the last call: waits for vblank, then
// copies dirty BG map rows, the palette, OAM and scroll registers. Palette
// and OAM writes during active display collide with the VDP's fetch on real
// hardware, which is why nothing here touches the chip directly.
void LP_VideoPresent(void);
// The two halves of LP_VideoPresent, for a profile that times the DMA
// blit into the back page apart from the vblank wait and the flip.
void LP_VideoBlit(void);
void LP_VideoFlip(void);
#ifdef LP_PIPELINE
// PIPELINE=1 builds (lp_video.c): LP_VideoQueue() commits the staged frame
// into a snapshot (waiting first for the last one to be out), and the
// conversion of the next frame may begin at once; the clock interrupt
// (LP_VideoBlankTick) publishes it in
// the next blank it lands early in; LP_VideoWaitQueued() returns once it
// is published, publishing it itself at the next blank if need be, and
// must come before anything is staged for the next frame.
// LP_VideoFields() counts the blanks the interrupt has seen.
void LP_VideoQueue(void);
void LP_VideoWaitQueued(void);
void LP_VideoBlankTick(void);
uint32_t LP_VideoFields(void);

// Debug (OAMDUMP=F builds, platform/lp_oamdump.c; the host model always):
// the sprite state staged for the next publish -- 128 OAM longwords, and
// OBJ_CTRL, OBJ_SUBPAL[0], OBJ_SUBPAL[1].
void LP_VideoObjState(uint32_t *oam, uint16_t *ctrl_subpal);
void LP_OamDump(void);
#endif
// The live backdrop image was rewritten inside this rectangle, so
// both VRAM pages have to carry those rows again (lp_video.c,
// page_pending). The playfield cache's patch calls it.
void LP_FbBackdropMark(int x, int y, int w, int h);

// Staging calls -- safe at any time, take effect at the next present.
void LP_PalSet(unsigned idx, uint16_t rgb555);
// Reads the staged value back, for effects that walk the whole palette
// a step at a time (the ending's flash and fade).
uint16_t LP_PalGet(unsigned idx);
void LP_Bg0Cell(unsigned cx, unsigned cy, uint16_t cell);
void LP_Bg1Cell(unsigned cx, unsigned cy, uint16_t cell);
void LP_Bg0Scroll(uint16_t x, uint16_t y);
void LP_Bg1Scroll(uint16_t x, uint16_t y);
void LP_OamSet(unsigned slot, uint32_t entry);
void LP_OamHide(unsigned slot);
void LP_OamHideAll(void);

// The two OBJ engines. OAM ids [0, split) belong to OBJ1
// and [split, 128) to OBJ0; OBJ0 draws above OBJ1, both above the bitmap,
// and the per-scanline fetch budget is awarded in id order, so OBJ1's
// sprites always win it. Each engine's 8-bit OAM tile field addresses the
// 256-cell window of char VRAM starting at cell win*256. Staged; takes
// effect at the next present, like the OAM itself.
void LP_ObjConfig(unsigned split, unsigned win0, unsigned win1);
// The palette banks (16 colours each, 0..15) behind an engine's four
// palslots. Staged.
void LP_ObjSubpal(unsigned engine, unsigned s0, unsigned s1, unsigned s2,
                  unsigned s3);
// The same for a BG layer's four palslots (init: banks 0..3 on both).
void LP_BgSubpal(unsigned layer, unsigned s0, unsigned s1, unsigned s2,
                 unsigned s3);

// Copy 4bpp char cells (32 bytes each) into tile VRAM. Init-time (before the
// layers are enabled) or vblank only; there is no staging buffer for char
// data, it is far too big to shadow.
void LP_TileUpload4(unsigned cell, const void *src, unsigned ncells);

// The same copy, performed inside a later present's blanking -- for a
// scene that builds its art mid-frame with the layers up. Up to four are
// queued and ONE goes up per present (~1 ms of the blank for 200 cells,
// beside the palette, the OAM and the maps); `src` must stay valid until
// then. A fifth is dropped.
void LP_TileUploadLater(unsigned cell, const void *src, unsigned ncells);

// Cheap entropy for anything that wants noise (raster position + pad lines).
uint8_t LP_Entropy(void);

// --- Bitmap framebuffer (BM0) --------------------------------------------
//
// The playfield strip: bubbles interlock on a half-cell/14-px lattice that
// no BG tile grid can express, so they render into a software framebuffer
// (full 256-wide, double-buffered in bitmap VRAM, DMA-blitted in bands --
// the loopy-shamus path). Index 0 is transparent; the BG backdrop shows
// through.

#define LP_FB_W 256
// The Loopy shows 224 or 240 lines (VDP MODE bit 1); the original runs
// 320x240, so the port keeps 240 unless VRES=224 (Makefile) says otherwise.
#ifndef LP_VRES
#define LP_VRES 240
#endif
#define LP_FB_H LP_VRES

// Whole-frame compose surface. Draw between LP_FbClear() and
// LP_VideoPresent().
uint8_t *LP_Fb(void);

// Restore the backdrop under everything drawn since the last call.
//
// Only the spans that were declared dirty are restored, so a frame that
// draws a handful of sprites over a cached field pays for those and not
// for 57344 bytes. Every writer into the surface must declare what it
// touched -- LP_FbTouch() below, and the primitives here do it for
// themselves. DIRTYTEST=1 checks the invariant this rests on (that the
// surface equals the backdrop the moment a clear returns) and is the
// way a missed writer is found.
void LP_FbClear(void);

// Declare that [x, x+w) x [y, y+h) of the framebuffer has been written.
// Clipped here, so a caller may pass its unclipped placement.
void LP_FbTouch(int x, int y, int w, int h);
// PROFT=11's boot bench: `reps` DMA transfers of `words` 16-bit words
// into the page not showing, each waited for.
void LP_VideoDmaBench(unsigned words, unsigned reps);
// PROFT=14's boot bench: the page not showing, and `reps` bands of
// `rows` row DMAs of `w` bytes into it.
uint8_t *LP_VideoBackPage(void);
void LP_VideoBlitRowsBench(unsigned w, unsigned rows, unsigned reps);
// A RAM-to-RAM copy by DMA (pass 34): on the console the DMAC moves a
// byte in 0.135 us against LP_CopyEq's 0.3, so every copy of a row or
// more goes this way. Falls back to LP_CopyEq when an address or the
// length is odd or the copy is short, and moves at most 2 KB a burst
// so the ITU keeps its ticks.
void LP_DmaCopy(uint8_t *d, const uint8_t *s, unsigned n);
// A rectangle copied by the CPU in one loop (pass 35): h rows of w
// bytes, the rows dstep and sstep apart, exact to the byte, longwords
// through the aligned middle of each row. On the console a data access
// is six cycles whatever its width, so what a small copy costs is its
// calls and setups, not its bytes: this makes one call of a band's
// eight rows, or a strip's, where there were eight.
void LP_FbCopy2D(uint8_t *d, const uint8_t *s, unsigned w, unsigned h,
                 unsigned dstep, unsigned sstep);
// PROFT=13: bytes the clear restored, bytes the blit sent, area the
// touches declared, dirty bands, DMA transfers -- since last asked.
void LP_VideoStats(uint32_t out[5]);

// The same for a writer that composes into `dst`, which may or may not
// be the framebuffer (BakeCellTo() bakes into the backdrop image as
// often as it draws into the frame). Any `dst` outside the framebuffer
// is ignored; a pointer into the middle of it is resolved to the row
// and column it starts at.
void LP_FbTouchAt(const void *dst, int x, int y, int w, int h);

// Declare the whole surface dirty: for a writer that cannot say what it
// touched, and for the frame after the backdrop itself changes.
void LP_FbTouchAll(void);

// Open and close a second accumulator over the same LP_FbTouch() calls,
// so a caller can learn the exact rectangle one run of drawing covered
// rather than deriving it. LP_FbTrackEnd() returns 0 when nothing was
// drawn and leaves the outputs alone. Nests two deep, and closing an
// inner run merges its rectangle into the enclosing one -- so a cached
// run inside a cached run still counts towards the outer rectangle.
void LP_FbTrackBegin(void);
int LP_FbTrackEnd(int *x, int *y, int *w, int *h);

// Nonzero once a clear has returned with the surface not matching the
// backdrop -- i.e. some writer did not declare itself. DIRTYTEST=1
// builds only; always zero otherwise.
int LP_FbDirtyFault(void);

// Full-frame base image (LP_FB_W x LP_FB_H bytes) that LP_FbClear()
// restores instead of black; NULL reverts to black. The pointer is
// retained -- the image must stay valid (it is composed once at scene
// build and reused every frame). Changing it makes the next clear a
// whole-surface one.
void LP_FbBackdrop(const uint8_t *image);

// As LP_FbBackdrop(), but for the caller who has just composed that
// exact image INTO the framebuffer: the surface already matches, so
// nothing is owed and the next clear stays a partial one. The playfield
// cache in lp_main.c publishes its rebuilt field this way.
void LP_FbBackdropAdopt(const uint8_t *image);

// As LP_FbBackdrop() but with an explicit source height `rows`: only
// the top LP_FB_H rows show at scroll 0, and vertical scroll wraps at
// `rows`. SNES BG maps are 256x256 px, so the scrolling title
// starfield passes 256 to keep seam-straddling tiles intact.
void LP_FbBackdropWrap(const uint8_t *image, unsigned rows);

// Shift the whole displayed page vertically by dy rows at the next
// present (the bitmap scroll register: no framebuffer work). Rows past
// the page's end wrap into the other page.
void LP_FbDisplayShift(int dy);

// An auxiliary bitmap layer (BM1) UNDER the framebuffer, for a scene that
// pans an image wider than the screen: the map. The 8bpp canvas is 256
// columns wide and BM1's horizontal scroll wraps at 256, so the layer is a
// ring of 256 columns the scene refills as the view moves (a column a
// frame at the pan's speed); its rows live where the second framebuffer
// page would be, so the framebuffer runs single-paged meanwhile (the
// showing page is written during display: a sprite may tear). Index 0 of
// the framebuffer is transparent on the VDP, so BM1 shows wherever the
// framebuffer's backdrop leaves 0.
// While it is open the bitmap canvas runs in its vertically split mode
// (two 256-row halves that wrap on their own), so the ring also wraps
// vertically within its half: a scene may pan an image taller than the
// screen with a ring of 256 rows (the title's photograph).
//   LP_VideoAuxOpen(y, rows)     BM1 at screen rows y .. y + rows - 1
//   LP_VideoAuxColumn(x, src, stride, rows)   ring column x (0..255) from
//                                src[0], src[stride], ...
//   LP_VideoAuxRow(y, src)       ring row y (0..255): 256 bytes
//   LP_VideoAuxScroll(x)         the ring column shown at the screen's left
//                                edge, applied at the next flip
//   LP_VideoAuxScrollY(y)        the ring row shown at screen row screen_y
//   LP_VideoAuxClose()           BM1 off, both pages back in use
void LP_VideoAuxOpen(int screen_y, int rows);
void LP_VideoAuxColumn(unsigned x, const uint8_t *src, unsigned stride, unsigned rows);
void LP_VideoAuxRow(unsigned y, const uint8_t *src);
void LP_VideoAuxScroll(unsigned x);
void LP_VideoAuxScrollY(unsigned y);
void LP_VideoAuxClose(void);

// Shift the restored backdrop (wrapping): destination (x,y) reads
// source ((x+ox) mod W, (y+oy) mod rows). Reset by LP_FbBackdrop().
void LP_FbBackdropScroll(unsigned ox, unsigned oy);

// Promise that the rectangle will be overwritten whole right after the
// next LP_FbClear() -- a cached strip about to be copied back -- so the
// clear need not restore what lies under it. Good for one clear; up to
// four a frame. A dirty band is skipped only when the whole of it lies
// inside one promised rectangle, so nothing outside is ever left stale.
int LP_FbClearSkip(int x, int y, int w, int h);

// Guards (pass 23): a rectangle a cache has put into the framebuffer,
// and the bounding box of every draw that has landed inside it since.
// Armed after the cache's own copy; LP_FbTouch grows the box on an
// intersecting touch; LP_FbGen() moves whenever the whole surface is
// rewritten. An empty box + the same generation + the clear's promise
// honoured = the framebuffer still holds the cache's image whole, and
// the copy back (and the blit of it) can be skipped; a small box means
// only that much of the image has to be put back. LP_FbGuardDirty
// returns -1 unarmed, 0 clean, 1 with the box. LP_FbTrackNote()
// reports a rectangle to the open tracker only, for a cache that was
// held rather than copied, so an enclosing cache still learns its
// extent.
#define LP_FB_GUARDS 8
uint32_t LP_FbGen(void);
void LP_FbGuardArm(unsigned id, int x, int y, int w, int h);
void LP_FbGuardDrop(unsigned id);
int LP_FbGuardDirty(unsigned id, int *x, int *y, int *w, int *h);
void LP_FbTrackNote(int x, int y, int w, int h);
// LP_FbTouch that leaves the guards in `skip` (a bit per id) alone: for
// a cache's copy over caches UNDER it, whose pixels its image already
// carries -- the launcher strip's over the wheel strip's.
void LP_FbTouchSkip(unsigned skip, int x, int y, int w, int h);
// Pixels the clear has left alone on such promises since last asked (the
// profiler's `K`, in KB a frame).
unsigned LP_FbSkippedBands(void);
// ...and the rectangles promised to it over the same span.
unsigned LP_FbSkipPromises(void);

// The image LP_FbClear() is currently restoring, or NULL for black.
// The playfield cache in lp_main.c watches this: any other screen that
// points the backdrop somewhere else has, by that act, invalidated it.
const uint8_t *LP_FbBackdropImage(void);

// 16x16 bubble at pixel (x, y) top-left, drawn with palette base
// `pal` (colours pal+1..pal+3, index 0 skipped as transparency).

// 16x16 sprite from four Loopy 4bpp cells (TL,TR,BL,BR; 32 bytes each,
// packed nibbles, even x high). Pixel index i (1..15) draws as pal+i;
// 0 is transparent. This is how the extracted SNES ball art renders.
void LP_FbCells16(const uint8_t cells[4][32], int x, int y, unsigned pal);

// General sprite: 8x8 (size16=0, cells[0] only) or 16x16 (size16=1,
// four cells), optionally mirrored horizontally. Declared as a pointer
// to cells so an 8x8 caller may pass a single 32-byte cell.
void LP_FbSprite(const uint8_t (*cells)[32], int size16, int x, int y,
                 unsigned pal, int hflip);

// As LP_FbSprite() but with the vertical flip too -- the ending's OAM
// records use both bits.
void LP_FbSpriteF(const uint8_t (*cells)[32], int size16, int x, int y,
                  unsigned pal, int hflip, int vflip);

// Small filled square (aim dots, debug marks), colour index c.

// --- SNES picture mode (platform/lp_snesvid.c) ----------------------------
//
// The configuration docs/video-design.md sec. 9 describes: split 64x32
// maps with an 8bpp BG0, bitmap VRAM as two 8bpp 256x256 halves, screen B
// overlaid on screen A. The framebuffer above (BM0 page flip) is not used
// in this mode. Everything below is staged and published by
// LP_VideoPresent() inside the blank, except the bitmap VRAM writes
// (LP_BitmapPut/Fill), which land at once.

// Switch the backend to this mode (once, after LP_VideoInit, before the
// first present). All layers start disabled.
void LP_VideoSnesMode(void);
// LAYER_CTRL, SCREENPRIO and BLEND, staged.
void LP_VideoDisplay(uint16_t layer_ctrl, uint16_t screenprio, uint16_t blend);
// BACKDROP_A, staged.
void LP_BackdropA(uint16_t rgb555);
// Bitmap layer `bm` (0-3) registers, staged: BM_SCROLLX/Y, BM_SCREENX/Y,
// BM_WIDTH (width - 1, clip in the high byte), BM_HEIGHT (height - 1).
void LP_BmLayer(unsigned bm, uint16_t scrollx, uint16_t scrolly, uint16_t screenx,
                uint16_t screeny, uint16_t width, uint16_t height);
// Char data bytes (an even count) for tile VRAM offset `off` counted from
// the char base (byte 8192): copied now, written in the next present's
// blank before the maps and OAM that may refer to them. A full queue is
// written at once (the caller's new chars are not on screen yet).
void LP_TileQueue(unsigned off, const uint8_t *src, unsigned n);
// Write the queue now: for a caller whose picture is black this frame.
void LP_TileFlush(void);
// Bitmap VRAM (8bpp, 0x20000 bytes: half 0 rows 0-255, half 1 rows
// 256-511), written directly.
void LP_BitmapPut(unsigned off, const uint8_t *src, unsigned n);
void LP_BitmapFill(unsigned off, uint8_t v, unsigned n);
// (Those are staged: written in the next present's blank, or at once when
// the queue is full.) Write the queue now.
void LP_BitmapFlush(void);

#endif
