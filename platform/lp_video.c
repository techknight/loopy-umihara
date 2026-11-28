// Shanghai: Triple Threat for the Casio Loopy
// Copyright (C) 2026 Derek Quenneville
// SPDX-License-Identifier: GPL-2.0-or-later
//
// Video backend: BG tile playfield + OBJ sprites, staged and published in
// vblank.
//
// Structure follows loopy-shamus (bitmap page flip) and loopy-maniac (OAM and
// palette staging discipline); the BG/OBJ register layouts are the ones
// verified against hardware in LoopyDOOM's platform/loopy_vdp.h and against
// LoopyMSE's render.cpp.
//
// Everything the game draws goes through shadow copies in work RAM:
//
//   - the two BG tilemaps, with a per-row dirty mask
//   - the 256-entry palette
//   - the 128-entry OAM
//   - the BG0 scroll pair (ceiling compression is a scroll, so it must flip
//     atomically with the map updates that accompany it)
//
// LP_VideoPresent() waits for vertical blanking and copies out only what
// changed. On real hardware, palette and OAM writes during active display
// collide with the VDP's own fetches and leave one-frame rows of coloured
// dots on screen; LoopyMSE does not model this, so the staging is load-
// bearing precisely where the emulator cannot show it. (See loopy-maniac's
// README, "what the first hardware report found".)
//

#include <string.h>

#include "loopy.h"

#include "lp_platform.h"
#include "lp_conlog.h"
#include "lp_video.h"

// --------------------------------------------------------------------------
// Shadow state
// --------------------------------------------------------------------------

static uint16_t bg_shadow[2][LP_BG_ROWS][LP_BG_COLS];
static uint32_t bg_dirty[2]; // bit r = row r needs publishing

static uint16_t pal_shadow[0x100];
static uint8_t pal_dirty;

static uint32_t oam_shadow[0x80];
static uint8_t oam_dirty;

static uint16_t obj_ctrl_shadow;
static uint16_t obj_subpal_shadow[2];
static uint16_t bg_subpal_shadow[2];
static uint8_t obj_dirty;

// Deferred char uploads (LP_TileUploadLater), one per present.
#define TILE_LATER_MAX 4
static struct {
	const void *src;
	unsigned cell, n;
} tile_later[TILE_LATER_MAX];
static unsigned tile_later_n;

static uint16_t bg0_scrollx, bg0_scrolly;
static uint16_t bg1_scrollx, bg1_scrolly;
static uint8_t scroll_dirty;

// Tile VRAM word offsets for the split 64x32 map configuration.
#define BG0_MAP_W 0u
#define BG1_MAP_W 2048u
#define CHAR_BASE_W 4096u // char data begins at byte 8192

// SNES picture mode (lp_video.h): staged display registers, bitmap layer
// registers and the char upload queue.
static uint8_t snes_mode;
static uint16_t disp_layer, disp_prio, disp_blend = BLEND_MATH, disp_backdrop;
static uint8_t disp_dirty;
static struct {
	uint16_t sx, sy, px, py, w, h;
} bm_shadow[4];
static uint8_t bm_dirty;
#define TQ_BYTES 16384u
#define TQ_MAX 512u
#ifdef LP_PIPELINE
// PIPELINE=1: the upload queues in two halves, one filling with the next
// frame while the other, the committed frame's, waits for its blank
// (LP_VideoQueue).
#define QSLOTS 2u
#else
#define QSLOTS 1u
#endif
#define TQ_SB (TQ_BYTES / QSLOTS)
#define TQ_SM (TQ_MAX / QSLOTS)
static uint8_t tq_data[QSLOTS][TQ_SB] __attribute__((aligned(4)));
static uint16_t tq_off[QSLOTS][TQ_SM], tq_len[QSLOTS][TQ_SM];
static unsigned tq_n[QSLOTS], tq_used[QSLOTS];
static unsigned qlive;   // the half being filled (always 0 without PIPELINE)
static void QueueFull(int tq);
// The bitmap write queue (LP_BitmapPut below), in halves the same way.
#define BQ_BYTES 12288u
#define BQ_MAX 256u
#define BQ_SB (BQ_BYTES / QSLOTS)
#define BQ_SM (BQ_MAX / QSLOTS)
static uint8_t bq_data[QSLOTS][BQ_SB] __attribute__((aligned(4)));
static uint32_t bq_off[QSLOTS][BQ_SM];
static uint16_t bq_len[QSLOTS][BQ_SM];
static uint8_t bq_fill[QSLOTS][BQ_SM];   // 1: fill with bq_data[start] (one byte stored)
static unsigned bq_n[QSLOTS], bq_used[QSLOTS];

// --------------------------------------------------------------------------
// Staging calls
// --------------------------------------------------------------------------

LP_RAMFUNC void LP_PalSet(unsigned idx, uint16_t rgb555)
{
	pal_shadow[idx & 0xFF] = rgb555;
	pal_dirty = 1;
}

uint16_t LP_PalGet(unsigned idx)
{
	return pal_shadow[idx & 0xFF];
}

// 1 << row as a table load: a shift by a variable amount is a libgcc
// call on the SH-1, and a cell store is made thousands of times on a
// screen load.
static const uint32_t bg_rowbit[LP_BG_ROWS] = {
	1u << 0, 1u << 1, 1u << 2, 1u << 3, 1u << 4, 1u << 5, 1u << 6, 1u << 7,
	1u << 8, 1u << 9, 1u << 10, 1u << 11, 1u << 12, 1u << 13, 1u << 14, 1u << 15,
	1u << 16, 1u << 17, 1u << 18, 1u << 19, 1u << 20, 1u << 21, 1u << 22, 1u << 23,
	1u << 24, 1u << 25, 1u << 26, 1u << 27, 1u << 28, 1u << 29, 1u << 30, 1u << 31,
};

LP_RAMFUNC static void BgCell(unsigned bg, unsigned cx, unsigned cy, uint16_t cell)
{
	cx &= LP_BG_COLS - 1;
	cy &= LP_BG_ROWS - 1;
	if (bg_shadow[bg][cy][cx] == cell)
		return;
	bg_shadow[bg][cy][cx] = cell;
	bg_dirty[bg] |= bg_rowbit[cy];
}

LP_RAMFUNC void LP_Bg0Cell(unsigned cx, unsigned cy, uint16_t cell)
{
	BgCell(0, cx, cy, cell);
}

LP_RAMFUNC void LP_Bg1Cell(unsigned cx, unsigned cy, uint16_t cell)
{
	BgCell(1, cx, cy, cell);
}

void LP_Bg0Scroll(uint16_t x, uint16_t y)
{
	if (bg0_scrollx == x && bg0_scrolly == y)
		return;
	bg0_scrollx = x;
	bg0_scrolly = y;
	scroll_dirty = 1;
}

void LP_Bg1Scroll(uint16_t x, uint16_t y)
{
	if (bg1_scrollx == x && bg1_scrolly == y)
		return;
	bg1_scrollx = x;
	bg1_scrolly = y;
	scroll_dirty = 1;
}

LP_ONCHIP void LP_OamSet(unsigned slot, uint32_t entry)
{
	slot &= 0x7F;
	if (oam_shadow[slot] == entry)
		return;
	oam_shadow[slot] = entry;
	oam_dirty = 1;
}

LP_RAMFUNC void LP_OamHide(unsigned slot)
{
	LP_OamSet(slot, LP_OAM_HIDDEN);
}

void LP_OamHideAll(void)
{
	unsigned i;

	// The shadow directly: 128 calls through LP_OamSet was 0.04 ms of
	// a game frame in the SNES picture mode.
	for (i = 0; i < 0x80; ++i)
		if (oam_shadow[i] != LP_OAM_HIDDEN) {
			oam_shadow[i] = LP_OAM_HIDDEN;
			oam_dirty = 1;
		}
}

void LP_ObjConfig(unsigned split, unsigned win0, unsigned win1)
{
	// b0-7 id_offs, b8-10 OBJ1's window, b11-13 OBJ0's, b14 8bpp
	// (LoopyMSE video.cpp OBJ_CTRL; LoopyDOOM and LoopyCirclePop run
	// the same split on hardware).
	uint16_t v = (uint16_t) (OBJ_FORMAT_4BPP | OBJ_TILEHIGH(win0 & 7, win1 & 7)
	                         | (split & 0xFF));

	if (obj_ctrl_shadow == v)
		return;
	obj_ctrl_shadow = v;
	obj_dirty = 1;
}

#ifdef LP_OAMDUMP
void LP_VideoObjState(uint32_t *oam, uint16_t *cs)
{
	memcpy(oam, oam_shadow, sizeof oam_shadow);
	cs[0] = obj_ctrl_shadow;
	cs[1] = obj_subpal_shadow[0];
	cs[2] = obj_subpal_shadow[1];
}
#endif

void LP_ObjSubpal(unsigned engine, unsigned s0, unsigned s1, unsigned s2,
                  unsigned s3)
{
	uint16_t v = (uint16_t) OBJ_SUBPAL(s0 & 15, s1 & 15, s2 & 15, s3 & 15);

	engine &= 1;
	if (obj_subpal_shadow[engine] == v)
		return;
	obj_subpal_shadow[engine] = v;
	obj_dirty = 1;
}

void LP_TileUpload4(unsigned cell, const void *src, unsigned ncells)
{
	// 16-bit stores into tile VRAM; the SH-1 is big-endian, so writing the
	// byte stream as words preserves byte order.
	volatile uint16_t *d = &VDP.TILE_VRAM[CHAR_BASE_W + cell * 16];
	const uint16_t *s = (const uint16_t *) src;
	unsigned words = ncells * 16;
	unsigned i;

	for (i = 0; i < words; ++i)
		d[i] = s[i];
}

void LP_TileUploadLater(unsigned cell, const void *src, unsigned ncells)
{
	if (tile_later_n == TILE_LATER_MAX)
		return;
	tile_later[tile_later_n].cell = cell;
	tile_later[tile_later_n].src = src;
	tile_later[tile_later_n].n = ncells;
	++tile_later_n;
}

void LP_BgSubpal(unsigned layer, unsigned s0, unsigned s1, unsigned s2,
                 unsigned s3)
{
	uint16_t v = (uint16_t) OBJ_SUBPAL(s0 & 15, s1 & 15, s2 & 15, s3 & 15);

	layer &= 1;
	if (bg_subpal_shadow[layer] == v)
		return;
	bg_subpal_shadow[layer] = v;
	obj_dirty = 1;
}

uint8_t LP_Entropy(void)
{
	// Raster position plus the pad lines: changes within a frame as well as
	// between frames. Same construction as loopy-shamus.
	return (uint8_t) (VDP.VCOUNT ^ (VDP.HCOUNT >> 3)
	                  ^ (uint8_t) VDP.IO_GAMEPAD[0]);
}

// --------------------------------------------------------------------------
// Bitmap framebuffer (playfield strip)
// --------------------------------------------------------------------------
//
// BM_MODE_8BPP_SHARED presents bitmap VRAM as one 256-wide canvas with a
// fixed stride, so the framebuffer is full-width even though the playfield
// only occupies the middle 128 px. Two LP_FB_H-row pages live at canvas y 0
// and y LP_FB_H; the flip is a single BM_SCROLLY store inside blanking (the VDP
// re-reads it every scanline, nothing latches). All per loopy-shamus.

// Only BARS=1 and WCR3TEST=1 builds draw into it; the SNES picture never
// does (LP_VideoSnesMode), so other builds neither clear nor blit it and
// the linker drops its 57 KB, which then holds translated code run from
// RAM (tools/recomp65816.py RAM_CHUNK_ADDRS).
#if defined(LP_BARS) || defined(LP_WCR3TEST)
#define LP_HAVE_FB 1
#endif
// The framebuffer's own routines run from RAM only where it exists: the
// linker keeps all of .ramfunc whole, and in RAM they would keep both
// themselves and the array. Elsewhere they sit in .text and are dropped.
#ifdef LP_HAVE_FB
#define FB_RAMFUNC LP_RAMFUNC
#else
#define FB_RAMFUNC
#endif

// Longword-aligned so the clear can copy 32 bits at a time; see
// FbRestore().
static uint8_t framebuffer[LP_FB_W * LP_FB_H] __attribute__((aligned(4)));
static int back_page;
// A whole-screen vertical offset applied at the flip (the bitmap's scroll
// register, free): the picture bounce of the stage clear. Rows past the
// page wrap into the other page's, which holds the same scene then.
static int fb_display_shift;

void LP_FbDisplayShift(int dy)
{
	fb_display_shift = dy & 511;
}

// What the last frame drew over the backdrop, as one horizontal span
// per band of eight scanlines.
//
// A whole-screen restore cost 7.8 ms of a 24 ms frame once the playfield
// cache stopped redrawing the field; what is
// actually overdrawn is the wheel, the score, a few sprites and the aim
// tracer's dots.
//
// The band is the point. Both obvious structures were measured and both
// were worse: a span per ROW restores the least (3.2 ms) but merging a
// 16x16 sprite into it is sixteen read-modify-writes, and at ~2 cycles a
// byte of RAM the bookkeeping cost 2.1 ms elsewhere in the frame; a LIST
// of rectangles is free to maintain but restores every overlap again and
// came to 6.5 ms. Eight rows to a band makes a sprite two or three
// updates and still merges the overlaps.
#define FB_BAND 8
#define FB_BANDS (LP_FB_H / FB_BAND)
// Empty is (LP_FB_W, 0), so a merge is two compares with no test for it.
static uint16_t band_lo[FB_BANDS], band_hi[FB_BANDS];
static int dirty_all = 1;
// The bands the page blit has to move (BlitToPage): what this frame
// drew, OR'd from the same LP_FbTouch calls the clear relies on and
// recorded whether or not dirty_all short-circuits the span
// bookkeeping, plus -- per VRAM page -- what the frame that page still
// holds drew. A band neither frame touched is the backdrop in both
// and is not sent; anything that changes the backdrop under
// everything (a new one, a scroll, a whole-surface clear) marks them
// all. Measured on a Floopy Drive:
// the whole 57 KB blit is 8.1 ms there, half a display field, and
// LoopyMSE completes it in no time at all -- which is how it went
// unnoticed. BLITALL=1 builds send every band, for an A/B on the
// console; PAGETEST=1 compares the page with the framebuffer after
// every blit and reddens the top of the screen on a mismatch.
#define BLIT_ALL ((1u << FB_BANDS) - 1u)
#if FB_BANDS > 31
#error "blit_mask holds at most 31 bands"
#endif
// Both start full: a page that has never been written holds nothing a
// frame could agree with, so the first blit into each sends everything.
static uint32_t blit_mask = BLIT_ALL;
static uint32_t page_mask[2] = { BLIT_ALL, BLIT_ALL };
// ...and the horizontal span of each of those bands, kept the way the
// clear keeps band_lo/hi, so a band a dotted line crossed sends a few
// words a row and not 2 KB. On the console the whole-band blit still
// read 5.8 ms on a quiet 1P frame: the aim tracer alone crosses twenty
// of the twenty-eight bands. Empty is (LP_FB_W, 0); a band whose
// backdrop moved (page_pending) goes whole regardless.
static uint16_t blit_lo[FB_BANDS], blit_hi[FB_BANDS];
static uint16_t page_lo[2][FB_BANDS], page_hi[2][FB_BANDS];
// ...and, per page, the bands where the BACKDROP has changed since
// that page was last written. A page holds frame N-2 = its backdrop
// plus what N-2 drew; frame N differs from it where N or N-2 drew
// (blit_mask, page_mask) OR where the backdrop under everything is
// no longer the same image -- a new scene, a scroll, the cached
// field patched in place (LP_FbBackdropMark). The first version of
// this blit forgot that third term and the page not written on the
// frame the ROUND card came down kept the card: PAGETEST found it
// within a second of play, at band 8 column 82, a backdrop colour
// on the page under a bubble in the frame.
static uint32_t page_pending[2] = { BLIT_ALL, BLIT_ALL };

// The auxiliary layer (lp_video.h): BM1's ring at canvas rows AUX_ROW0..,
// inside the second page's rows; its registers go out at the flip.
#define AUX_ROW0 256
static uint8_t aux_on, aux_dirty;
static int aux_screen_y, aux_rows;
static unsigned aux_scroll, aux_scroll_y;

void LP_VideoAuxOpen(int screen_y, int rows)
{
	aux_on = 1;
	aux_dirty = 1;
	aux_screen_y = screen_y;
	aux_rows = rows;
	aux_scroll = 0;
	aux_scroll_y = 0;
	back_page = 0;                           // single-paged: the showing page is page 0
}

void LP_VideoAuxRow(unsigned y, const uint8_t *src)
{
	volatile uint8_t *v = &VDP.BITMAP_VRAM_8BIT[(AUX_ROW0 + (y & 255)) * LP_FB_W];
	unsigned c;

	for (c = 0; c < LP_FB_W; ++c)
		v[c] = src[c];
}

void LP_VideoAuxScrollY(unsigned y)
{
	aux_scroll_y = y & 255;
	aux_dirty = 1;
}

void LP_VideoAuxColumn(unsigned x, const uint8_t *src, unsigned stride, unsigned rows)
{
	volatile uint8_t *v = &VDP.BITMAP_VRAM_8BIT[AUX_ROW0 * LP_FB_W + (x & 255)];
	unsigned r;

	for (r = 0; r < rows; ++r, v += LP_FB_W, src += stride)
		*v = *src;
}

void LP_VideoAuxScroll(unsigned x)
{
	aux_scroll = x & 255;
	aux_dirty = 1;
}

void LP_VideoAuxClose(void)
{
	aux_on = 0;
	aux_dirty = 1;
	// the ring overwrote page 1: it owes a whole frame
	page_pending[1] = BLIT_ALL;
	page_mask[1] = BLIT_ALL;
}

// Bumped by BlitMarkAll: the whole surface is about to be rewritten
// (pass 23's held strips compare against it; LP_FbGen).
static uint32_t fb_gen;

static void BlitMarkAll(void)
{
	unsigned b;

	// Whatever a cache thought the surface held, it is about to be
	// rewritten whole.
	++fb_gen;
	blit_mask = BLIT_ALL;
	page_pending[0] = BLIT_ALL;
	page_pending[1] = BLIT_ALL;
	for (b = 0; b < FB_BANDS; ++b) {
		blit_lo[b] = 0;
		blit_hi[b] = LP_FB_W;
	}
}
#ifdef LP_PAGETEST
static int page_fault;
static unsigned page_fault_at;
static uint8_t page_fault_val;
#endif
// Rectangles the caller promises to overwrite whole right after the next
// clear -- a cached strip about to be copied back (lp_main.c
// ClearSkipStrips). A dirty band lying entirely
// inside one is not restored: every pixel the clear would put back is
// about to be covered. The promise is good for one clear.
#define FB_SKIPS 8
static int skip_x0[FB_SKIPS], skip_x1[FB_SKIPS];
static int skip_y0[FB_SKIPS], skip_y1[FB_SKIPS];
static unsigned nskip;

// Guards, pass 23 (lp_video.h). guard_bands is the union of the armed
// guards' bands, so a touch outside them costs one AND in LP_FbTouch.
static int guard_x0[LP_FB_GUARDS], guard_x1[LP_FB_GUARDS];
static int guard_y0[LP_FB_GUARDS], guard_y1[LP_FB_GUARDS];
// ...and the box of what landed inside since it was armed (dx0 >= dx1
// = nothing).
static int guard_dx0[LP_FB_GUARDS], guard_dx1[LP_FB_GUARDS];
static int guard_dy0[LP_FB_GUARDS], guard_dy1[LP_FB_GUARDS];
static uint8_t guard_on[LP_FB_GUARDS];
static uint32_t guard_bands;
// The armed guards as a list (pass 36), so a touch walks the two or
// three that are armed rather than reading all eight guards' bounds:
// on the console every read is six cycles and a touch is made thirty-
// odd times a frame.
static uint8_t guard_list[LP_FB_GUARDS], guard_n;

uint32_t LP_FbGen(void)
{
	return fb_gen;
}

static void GuardBands(void)
{
	unsigned i;

	guard_bands = 0;
	guard_n = 0;
	for (i = 0; i < LP_FB_GUARDS; ++i)
		if (guard_on[i]) {
			int b = guard_y0[i] / FB_BAND;
			int b1 = (guard_y1[i] - 1) / FB_BAND;

			guard_bands |= ((1u << (unsigned) (b1 - b + 1)) - 1u)
			               << (unsigned) b;
			guard_list[guard_n++] = (uint8_t) i;
		}
}

void LP_FbGuardArm(unsigned id, int x, int y, int w, int h)
{
	if (id >= LP_FB_GUARDS || w <= 0 || h <= 0)
		return;
	guard_x0[id] = x;
	guard_x1[id] = x + w;
	guard_y0[id] = y < 0 ? 0 : y;
	guard_y1[id] = y + h > LP_FB_H ? LP_FB_H : y + h;
	guard_on[id] = 1;
	guard_dx0[id] = LP_FB_W;
	guard_dx1[id] = 0;
	guard_dy0[id] = LP_FB_H;
	guard_dy1[id] = 0;
	GuardBands();
}

void LP_FbGuardDrop(unsigned id)
{
	if (id >= LP_FB_GUARDS)
		return;
	guard_on[id] = 0;
	GuardBands();
}

int LP_FbGuardDirty(unsigned id, int *x, int *y, int *w, int *h)
{
	if (id >= LP_FB_GUARDS || !guard_on[id])
		return -1;
	if (guard_dx0[id] >= guard_dx1[id] || guard_dy0[id] >= guard_dy1[id])
		return 0;
	*x = guard_dx0[id];
	*y = guard_dy0[id];
	*w = guard_dx1[id] - guard_dx0[id];
	*h = guard_dy1[id] - guard_dy0[id];
	return 1;
}

FB_RAMFUNC static void GuardTouch(unsigned skip, int x0, int y0, int x1,
                                  int y1)
{
	unsigned k;

	for (k = 0; k < guard_n; ++k) {
		unsigned i = guard_list[k];
		int ix0, iy0, ix1, iy1;

		if ((skip & (1u << i)) || x0 >= guard_x1[i]
		    || x1 <= guard_x0[i] || y0 >= guard_y1[i]
		    || y1 <= guard_y0[i])
			continue;
		// The part inside the guard, into its box.
		ix0 = x0 > guard_x0[i] ? x0 : guard_x0[i];
		ix1 = x1 < guard_x1[i] ? x1 : guard_x1[i];
		iy0 = y0 > guard_y0[i] ? y0 : guard_y0[i];
		iy1 = y1 < guard_y1[i] ? y1 : guard_y1[i];
		if (ix0 < guard_dx0[i])
			guard_dx0[i] = ix0;
		if (ix1 > guard_dx1[i])
			guard_dx1[i] = ix1;
		if (iy0 < guard_dy0[i])
			guard_dy0[i] = iy0;
		if (iy1 > guard_dy1[i])
			guard_dy1[i] = iy1;
	}
}
static unsigned skip_bands;   // pixels skipped since last asked (profiler)
// Byte counts for PROFT=13 (LP_VideoStats): what the clear restored,
// what the blit sent, the area the touches declared, dirty bands and
// DMA transfers -- so the hull's inflation can be read, not guessed.
static uint32_t stat_restore, stat_blit, stat_touch, stat_bands, stat_dmas;

void LP_VideoStats(uint32_t out[5])
{
	out[0] = stat_restore;
	out[1] = stat_blit;
	out[2] = stat_touch;
	out[3] = stat_bands;
	out[4] = stat_dmas;
	stat_restore = stat_blit = stat_touch = stat_bands = stat_dmas = 0;
}
static unsigned skip_promises;   // rectangles promised, likewise

unsigned LP_FbSkippedBands(void)
{
	unsigned n = skip_bands;

	skip_bands = 0;
	return n;
}

unsigned LP_FbSkipPromises(void)
{
	unsigned n = skip_promises;

	skip_promises = 0;
	return n;
}

int LP_FbClearSkip(int x, int y, int w, int h)
{
	if (nskip >= FB_SKIPS || w <= 0 || h <= 0)
		return 0;
	skip_x0[nskip] = x;
	skip_x1[nskip] = x + w;
	skip_y0[nskip] = y;
	skip_y1[nskip] = y + h;
	++nskip;
	return 1;
}

// Whether band b's dirty span [lo, hi) lies inside the promised
// rectangles that cover the band's rows -- their UNION: the two versus
// launcher strips sit side by side in the same bands, and a frame that
// touched both dirties the band from one to the other.
// Whether pixel (x, y) lies inside a promised rectangle.
static int Promised(int x, int y)
{
	unsigned k;

	for (k = 0; k < nskip; ++k)
		if (y >= skip_y0[k] && y < skip_y1[k] && x >= skip_x0[k]
		    && x < skip_x1[k])
			return 1;
	return 0;
}

static void RestoreBand(unsigned b, unsigned lo, unsigned hi);
#ifdef LP_DIRTYTEST
static int dirty_fault;
#endif

void LP_FbTouchAll(void)
{
	dirty_all = 1;
	BlitMarkAll();
}

// The live backdrop image was rewritten inside this rectangle (the
// playfield cache's patch): both pages have to carry those bands
// again, whether or not a frame draws there.
void LP_FbBackdropMark(int x, int y, int w, int h)
{
	int y1 = y + h, b, b1;
	uint32_t m;

	(void) x;
	(void) w;
	if (y < 0)
		y = 0;
	if (y1 > LP_FB_H)
		y1 = LP_FB_H;
	if (y >= y1)
		return;
	b = y / FB_BAND;
	b1 = (y1 - 1) / FB_BAND;
	m = ((1u << (unsigned) (b1 - b + 1)) - 1u) << (unsigned) b;
	page_pending[0] |= m;
	page_pending[1] |= m;
	// The image under a cache in those rows is not what it was.
	if (m & guard_bands)
		GuardTouch(0, 0, y, LP_FB_W, y1);
}

// A second, finer accumulator over the same calls, opened and closed
// around one run of drawing so the caller learns the exact rectangle it
// covered. The strip cache uses it instead of a hand-derived rectangle:
// a bound worked out on paper is one crew pose away from clipping a
// pixel, where this is what the primitives themselves reported.
// Two deep, because one cached run sits inside another: the base wheel
// is a strip of its own inside the launcher's. Closing an inner run
// MERGES it into the enclosing one, so the outer rectangle still covers
// everything drawn under it -- including a run that was restored from a
// cache rather than drawn.
#define TRK_DEPTH 2
static int trk_on;
FB_RAMFUNC static void TouchNow(unsigned skip, int x, int y, int w, int h);
static int trk_x0[TRK_DEPTH], trk_y0[TRK_DEPTH];
static int trk_x1[TRK_DEPTH], trk_y1[TRK_DEPTH];

void LP_FbTrackBegin(void)
{
	if (trk_on >= TRK_DEPTH)
		return;
	trk_x0[trk_on] = LP_FB_W;
	trk_y0[trk_on] = LP_FB_H;
	trk_x1[trk_on] = 0;
	trk_y1[trk_on] = 0;
	++trk_on;
}

void LP_FbTrackNote(int x, int y, int w, int h)
{
	int t = trk_on - 1;
	int x1 = x + w, y1 = y + h;

	if (t < 0)
		return;
	if (x < 0)
		x = 0;
	if (y < 0)
		y = 0;
	if (x1 > LP_FB_W)
		x1 = LP_FB_W;
	if (y1 > LP_FB_H)
		y1 = LP_FB_H;
	if (x >= x1 || y >= y1)
		return;
	if (x < trk_x0[t])
		trk_x0[t] = x;
	if (y < trk_y0[t])
		trk_y0[t] = y;
	if (x1 > trk_x1[t])
		trk_x1[t] = x1;
	if (y1 > trk_y1[t])
		trk_y1[t] = y1;
}

int LP_FbTrackEnd(int *x, int *y, int *w, int *h)
{
	int i;

	if (trk_on <= 0)
		return 0;
	--trk_on;
	i = trk_on;
	if (i > 0) {
		if (trk_x0[i] < trk_x0[i - 1])
			trk_x0[i - 1] = trk_x0[i];
		if (trk_y0[i] < trk_y0[i - 1])
			trk_y0[i - 1] = trk_y0[i];
		if (trk_x1[i] > trk_x1[i - 1])
			trk_x1[i - 1] = trk_x1[i];
		if (trk_y1[i] > trk_y1[i - 1])
			trk_y1[i - 1] = trk_y1[i];
	}
	if (trk_x0[i] >= trk_x1[i] || trk_y0[i] >= trk_y1[i])
		return 0;
	*x = trk_x0[i];
	*y = trk_y0[i];
	*w = trk_x1[i] - trk_x0[i];
	*h = trk_y1[i] - trk_y0[i];
	// Pass 37: the touches made while this tracker was open were
	// deferred to here. The outermost close declares the hull once
	// (a nested close has just widened its parent, which will). The
	// strip's own guard is dropped before its keep comes here, so
	// the hull never dirties it.
	if (i == 0)
		TouchNow(0, *x, *y, *w, *h);
	return 1;
}

FB_RAMFUNC void LP_FbTouch(int x, int y, int w, int h)
{
	LP_FbTouchSkip(0, x, y, w, h);
}

// While a strip's tracker is open the touch only widens the tracker
// (pass 37): on the console a touch is 39 us bare and 73 with guards
// over the spot (PROFT=15), a strip is ten or so draws, and its keep
// copies the hull and its release restores it anyway -- so the bands,
// the blit's record and the guards learn the hull once, at the close,
// a superset of the pieces and no more bytes than were already moved.
FB_RAMFUNC void LP_FbTouchSkip(unsigned skip, int x, int y, int w, int h)
{
	if (trk_on) {
		int t = trk_on - 1;
		int x1 = x + w, y1 = y + h;
		int tx = x < 0 ? 0 : x, ty = y < 0 ? 0 : y;
		int tx1 = x1 > LP_FB_W ? LP_FB_W : x1;
		int ty1 = y1 > LP_FB_H ? LP_FB_H : y1;

		if (tx < tx1 && ty < ty1) {
			if (tx < trk_x0[t])
				trk_x0[t] = tx;
			if (ty < trk_y0[t])
				trk_y0[t] = ty;
			if (tx1 > trk_x1[t])
				trk_x1[t] = tx1;
			if (ty1 > trk_y1[t])
				trk_y1[t] = ty1;
		}
		return;
	}
	TouchNow(skip, x, y, w, h);
}

// The touch proper: the bands the clear restores, the blit's record,
// and the guards.
FB_RAMFUNC static void TouchNow(unsigned skip, int x, int y, int w, int h)
{
	int x1 = x + w, y1 = y + h, b, b1;

	if (x < 0)
		x = 0;
	if (y < 0)
		y = 0;
	if (x1 > LP_FB_W)
		x1 = LP_FB_W;
	if (y1 > LP_FB_H)
		y1 = LP_FB_H;
	if (x >= x1 || y >= y1)
		return;
	stat_touch += (uint32_t) (x1 - x) * (uint32_t) (y1 - y);
	b = y / FB_BAND;
	b1 = (y1 - 1) / FB_BAND;
	// The blit's record is kept even when the clear's is moot.
	{
		uint32_t m = ((1u << (unsigned) (b1 - b + 1)) - 1u)
		             << (unsigned) b;

		blit_mask |= m;
		if (m & guard_bands)
			GuardTouch(skip, x, y, x1, y1);
	}
	{
		int bb;

		for (bb = b; bb <= b1; ++bb) {
			if (x < blit_lo[bb])
				blit_lo[bb] = (uint16_t) x;
			if (x1 > blit_hi[bb])
				blit_hi[bb] = (uint16_t) x1;
		}
	}
	if (dirty_all)
		return;
	for (; b <= b1; ++b) {
		if (x < band_lo[b])
			band_lo[b] = (uint16_t) x;
		if (x1 > band_hi[b])
			band_hi[b] = (uint16_t) x1;
	}
}

FB_RAMFUNC void LP_FbTouchAt(const void *dst, int x, int y, int w, int h)
{
	const uint8_t *p = (const uint8_t *) dst;
	unsigned off;

	if (p < framebuffer || p >= framebuffer + sizeof framebuffer)
		return;
	off = (unsigned) (p - framebuffer);
	LP_FbTouch(x + (int) (off % LP_FB_W), y + (int) (off / LP_FB_W), w, h);
}

int LP_FbDirtyFault(void)
{
#ifdef LP_DIRTYTEST
	return dirty_fault;
#else
	return 0;
#endif
}

static void DirtyReset(void)
{
	unsigned b;

	for (b = 0; b < FB_BANDS; ++b) {
		band_lo[b] = LP_FB_W;
		band_hi[b] = 0;
	}
}

// One span. Source and destination are the same offset into two
// 4-aligned buffers. By DMA since pass 34 (LP_DmaCopy): the console's
// PROFT=11 bench put a CPU copy at 0.3 us a byte and a DMA at 4.5 us
// a transfer plus 0.135 a byte, and a span is a row of 32 px or more
// nearly always.
FB_RAMFUNC static void RestoreSpan(uint8_t *d, const uint8_t *s, unsigned n)
{
	stat_restore += n;
	LP_DmaCopy(d, s, n);
}

#define PAGE_SCROLLY(p) ((uint16_t) ((p) ? LP_FB_H : 0))
#define PAGE_VRAM_OFF(p) ((uint32_t) ((p) ? LP_FB_W * LP_FB_H : 0))

// DMA blit in bands: burst mode holds the bus, and a whole-frame burst
// would swallow several 2 ms ITU1 ticks (MIDI byte clock, pad sampling).
// 8 rows = 1024 words per burst, well inside one tick.
#define DMAC_CHCR_BLIT 0x5C19 // DE, 16-bit, burst, auto-request, both inc
static void Dma(const uint8_t *src, uint32_t dst, unsigned words);
#define DMAC_CHCR_TE 0x0002
#define DMA_SPIN_MAX 100000u
#define BLIT_ROWS 8
#if BLIT_ROWS != FB_BAND
#error "the blit's bands are the clear's bands"
#endif

// A 16x16 shaded ball, one byte per pixel holding colour offset 0..3
// (0 = transparent). Built once at init; LP_FbBubble adds the palette base.



uint8_t *LP_Fb(void)
{
	return framebuffer;
}

static const uint8_t *fb_backdrop;
static uint16_t fb_scroll_x;
static uint16_t fb_scroll_y;      // the wrapped backdrop's rows exceed 255 (the title's 512)
static uint16_t fb_rows = LP_FB_H;

void LP_FbBackdrop(const uint8_t *image)
{
	LP_FbBackdropWrap(image, LP_FB_H);
}

// Source image with `rows` rows (wrap height). The SNES BG maps are
// 32x32 tiles = 256x256 px, so the scrolling title starfield needs a
// 256-row source to wrap at the hardware's 256px seam.
void LP_FbBackdropWrap(const uint8_t *image, unsigned rows)
{
	fb_backdrop = image;
	fb_rows = (uint16_t) rows;
	fb_scroll_x = 0;
	fb_scroll_y = 0;
	// What a clear owes is measured against the backdrop, so a new one
	// owes the whole surface -- and the blits after that clear too.
	dirty_all = 1;
	BlitMarkAll();
}

void LP_FbBackdropAdopt(const uint8_t *image)
{
	fb_backdrop = image;
	fb_rows = LP_FB_H;
	fb_scroll_x = 0;
	fb_scroll_y = 0;
	// The caller composed this image into the framebuffer itself, so
	// the surface already matches and nothing is outstanding.
	dirty_all = 0;
	DirtyReset();
}

// Restore with the backdrop shifted: destination (x, y) reads source
// ((x + ox) % W, (y + oy) % rows). The title starfield scrolls this way.
void LP_FbBackdropScroll(unsigned ox, unsigned oy)
{
	fb_scroll_x = (uint16_t) (ox % LP_FB_W);
	fb_scroll_y = (uint16_t) (oy % fb_rows);
	dirty_all = 1;
	BlitMarkAll();
}

const uint8_t *LP_FbBackdropImage(void)
{
	return fb_backdrop;
}

// Restore the whole surface, whatever the backdrop is.
FB_RAMFUNC static void FbRestoreAll(void)
{
	if (!fb_backdrop) {
		memset(framebuffer, 0, sizeof framebuffer);
		return;
	}
	if (fb_scroll_x == 0 && fb_scroll_y == 0) {
		// Both buffers are aligned, so move it a longword at a
		// time rather than leave it to whatever the libc memcpy
		// decides -- that was worth 13.7 -> 6.7 ms when this ran
		// every frame; grouped in eights
		// since pass 20 (LP_CopyEq, lp_video.h).
		if (((unsigned long) fb_backdrop & 3ul) != 0) {
			memcpy(framebuffer, fb_backdrop, sizeof framebuffer);
			return;
		}
		// 28 bursts of 2 KB (pass 34): about 8 ms on the console
		// against 17 by the CPU.
		LP_DmaCopy(framebuffer, fb_backdrop, sizeof framebuffer);
		return;
	}
	{
		unsigned y, sy = fb_scroll_y;
		unsigned right = LP_FB_W - fb_scroll_x;

		for (y = 0; y < LP_FB_H; ++y) {
			const uint8_t *src = fb_backdrop + sy * LP_FB_W;
			uint8_t *dst = framebuffer + y * LP_FB_W;

			memcpy(dst, src + fb_scroll_x, right);
			memcpy(dst + right, src, fb_scroll_x);
			if (++sy >= fb_rows)
				sy = 0;
		}
	}
}

#ifdef LP_DIRTYTEST
// The invariant the partial clear rests on: when a clear returns, the
// surface is the backdrop. A writer that did not declare itself leaves
// its pixels behind, and this is what finds it -- anywhere in the port,
// not only in the paths a screenshot happens to cover.
static void DirtyCheck(void)
{
	unsigned i;

	if (dirty_fault)
		return;
	if (!fb_backdrop) {
		for (i = 0; i < sizeof framebuffer; ++i)
			if (framebuffer[i]) {
				dirty_fault = 1;
				return;
			}
		return;
	}
	if (fb_scroll_x || fb_scroll_y)
		return; // the scrolled path always restores everything
	// A pixel inside a promised rectangle (LP_FbClearSkip) is about to
	// be overwritten by the strip's copy and is not the backdrop yet;
	// STRIPTEST and CACHETEST check the frame it ends up in.
	for (i = 0; i < sizeof framebuffer; ++i) {
		if (framebuffer[i] != fb_backdrop[i]
		    && !(nskip && Promised((int) (i % LP_FB_W),
		                           (int) (i / LP_FB_W)))) {
			dirty_fault = 1;
			return;
		}
	}
}
#endif

// Restore band b's dirty span [lo, hi) less the promised rectangles that
// cover the band's rows -- so a shot crossing the launcher's bands still
// gets the middle of the span put back while the strips' own rectangles
// are left for their copies. The intervals are few (four at most) and
// walked in x order from the span's start.
FB_RAMFUNC static void RestoreBand(unsigned b, unsigned lo, unsigned hi)
{
	int y0 = (int) (b * FB_BAND), y1 = y0 + FB_BAND;
	unsigned cur = lo, k, y;

	while (cur < hi) {
		unsigned next = hi, jump = 0;

		for (k = 0; k < nskip; ++k) {
			if (y0 < skip_y0[k] || y1 > skip_y1[k])
				continue;
			if ((unsigned) skip_x1[k] <= cur)
				continue;
			if ((unsigned) skip_x0[k] <= cur) {
				if ((unsigned) skip_x1[k] > jump)
					jump = (unsigned) skip_x1[k];
			} else if ((unsigned) skip_x0[k] < next) {
				next = (unsigned) skip_x0[k];
			}
		}
		if (jump) {
			// Covered from `cur`: skip to the far edge.
			skip_bands += ((jump < hi ? jump : hi) - cur) * FB_BAND;
			cur = jump;
			continue;
		}
		if (next > cur) {
			unsigned off = b * (FB_BAND * LP_FB_W) + cur, w = next - cur;

			stat_restore += w * FB_BAND;
			LP_FbCopy2D(framebuffer + off, fb_backdrop + off, w,
			            FB_BAND, LP_FB_W, LP_FB_W);
			(void) y;
		}
		cur = next;
	}
}

FB_RAMFUNC void LP_FbClear(void)
{
	unsigned i, y;

	// The scrolled backdrop moves every pixel under everything, so
	// there is nothing partial to do; only the title uses it.
	if (dirty_all || fb_scroll_x || fb_scroll_y || !fb_backdrop) {
		FbRestoreAll();
		// Every row was rewritten, so every band goes to both pages.
		BlitMarkAll();
		dirty_all = 0;
		DirtyReset();
		// A whole-surface restore honours no promise: the promised
		// rectangles are restored with everything else.
		skip_promises += nskip;
		nskip = 0;
#ifdef LP_DIRTYTEST
		DirtyCheck();
#endif
		return;
	}
	for (i = 0; i < FB_BANDS; ++i) {
		unsigned lo = band_lo[i], hi = band_hi[i], off, w;

		if (lo >= hi)
			continue;
		++stat_bands;
		band_lo[i] = LP_FB_W;
		band_hi[i] = 0;
		if (nskip) {
			RestoreBand(i, lo, hi);
			continue;
		}
		off = i * (FB_BAND * LP_FB_W) + lo;
		w = hi - lo;
		if (w == LP_FB_W) {
			// The whole band is one 2 KB run: one transfer.
			RestoreSpan(framebuffer + off, fb_backdrop + off,
			            FB_BAND * LP_FB_W);
			continue;
		}
		// The eight rows in one loop (pass 35).
		stat_restore += w * FB_BAND;
		LP_FbCopy2D(framebuffer + off, fb_backdrop + off, w, FB_BAND,
		            LP_FB_W, LP_FB_W);
		(void) y;
	}
#ifdef LP_DIRTYTEST
	DirtyCheck();   // with the promises still known, to skip them
#endif
	skip_promises += nskip;
	nskip = 0;
}

// Clip a w-wide, h-tall blit at (x, y) to the framebuffer, as the
// half-open source range [*p0, *p1). Returns 0 if nothing is visible.
//
// Every blitter below starts here rather than testing each pixel: two
// compares a pixel was the single largest line item in the frame,
// and they answer the same question for a whole row.
FB_RAMFUNC static int FbClip(int x, int y, int w, int h, int *px0, int *px1,
                  int *py0, int *py1)
{
	*px0 = x < 0 ? -x : 0;
	*px1 = x + w > LP_FB_W ? LP_FB_W - x : w;
	*py0 = y < 0 ? -y : 0;
	*py1 = y + h > LP_FB_H ? LP_FB_H - y : h;
	return *px0 < *px1 && *py0 < *py1;
}


// One 8-pixel row of a Loopy 4bpp cell, unpacked to a byte a pixel.
// Four source bytes, eight stores, no per-pixel shift count.
FB_RAMFUNC static void FbUnpack8(uint8_t *out, const uint8_t *src)
{
	unsigned k;

	for (k = 0; k < 4; ++k) {
		uint8_t b = src[k];

		out[k * 2] = (uint8_t) (b >> 4);
		out[k * 2 + 1] = (uint8_t) (b & 0x0F);
	}
}

// Eight pixels of one source row, straight from the four nibble pairs.
// `step` is +1 or -1: an h-flip is a backwards walk of the destination,
// which costs nothing. A source byte of zero is two transparent pixels
// and is skipped whole -- between a quarter and a half of the launcher
// art, measured over the wheel, the pointer and the crew sheets.
FB_RAMFUNC static void FbRun8(uint8_t *p, int step, const uint8_t *cd, unsigned pal)
{
	const int s2 = step * 2;
	unsigned k;

	for (k = 0; k < 4; ++k) {
		unsigned b = cd[k];

		if (b) {
			unsigned i = b >> 4;

			if (i)
				p[0] = (uint8_t) (pal + i);
			i = b & 0x0F;
			if (i)
				p[step] = (uint8_t) (pal + i);
		}
		p += s2;
	}
}

FB_RAMFUNC void LP_FbSpriteF(const uint8_t (*cells)[32], int size16, int x, int y,
                  unsigned pal, int hflip, int vflip)
{
	int w = size16 ? 16 : 8;
	int px0, px1, py0, py1, px, py;

	if (!FbClip(x, y, w, w, &px0, &px1, &py0, &py1))
		return;
	LP_FbTouch(x + px0, y + py0, px1 - px0, py1 - py0);
	if (px0 == 0 && px1 == w) {
		// Nothing clipped horizontally, which is nearly always:
		// take the nibbles straight to the destination instead of
		// unpacking a row and reading it back, and let an h-flip
		// be a backwards walk. See BakeCellTo():
		// same loop, same reason.
		//
		// Pass 10 hoisted the per-ROW work out of it as well. Down
		// a run of rows inside one quad row the source advances
		// four bytes a row (backwards for a v-flip) and the
		// destination one LP_FB_W, so both are pointers to bump
		// rather than a multiply, two selects and a pair of shifts
		// per row -- which for an 8x8 cell was as much work again
		// as the eight pixels it set up.
		const int step = hflip ? -1 : 1;
		const int cstep = vflip ? -4 : 4;
		uint8_t *row = framebuffer + (y + py0) * LP_FB_W + x
		             + (hflip ? w - 1 : 0);

		py = py0;
		while (py < py1) {
			int sy = vflip ? (w - 1 - py) : py;
			int qrow = ((sy >> 3) & 1) << 1;
			unsigned off = (unsigned) (sy & 7) * 4;
			const uint8_t *c0 = cells[qrow] + off;
			// Rows left before the quad row changes under us.
			int n = vflip ? (sy & 7) + 1 : 8 - (sy & 7);

			if (n > py1 - py)
				n = py1 - py;
			py += n;
			if (w == 8) {
				while (n--) {
					FbRun8(row, step, c0, pal);
					c0 += cstep;
					row += LP_FB_W;
				}
			} else {
				const uint8_t *c1 = cells[qrow + 1] + off;

				while (n--) {
					FbRun8(row, step, c0, pal);
					FbRun8(row + 8 * step, step, c1, pal);
					c0 += cstep;
					c1 += cstep;
					row += LP_FB_W;
				}
			}
		}
		return;
	}
	for (py = py0; py < py1; ++py) {
		// The cell pair a row comes from, and the row inside it:
		// both fixed for the whole row, where the old loop worked
		// them out again for every pixel.
		int sy = vflip ? (w - 1 - py) : py;
		int qrow = ((sy >> 3) & 1) << 1;
		unsigned off = (unsigned) (sy & 7) * 4;
		uint8_t *dst = framebuffer + (y + py) * LP_FB_W + x;
		uint8_t line[16];

		FbUnpack8(line, cells[qrow] + off);
		if (w == 16)
			FbUnpack8(line + 8, cells[qrow + 1] + off);
		if (hflip) {
			int a = 0, b = w - 1;

			for (; a < b; ++a, --b) {
				uint8_t t = line[a];

				line[a] = line[b];
				line[b] = t;
			}
		}
		for (px = px0; px < px1; ++px) {
			uint8_t i = line[px];

			if (i)
				dst[px] = (uint8_t) (pal + i);
		}
	}
}

void LP_FbCells16(const uint8_t cells[4][32], int x, int y, unsigned pal)
{
	// Same quad layout, same transparency, same clipping -- it was a
	// second copy of the sprite loop.
	LP_FbSpriteF(cells, 1, x, y, pal, 0, 0);
}

void LP_FbSprite(const uint8_t (*cells)[32], int size16, int x, int y,
                 unsigned pal, int hflip)
{
	LP_FbSpriteF(cells, size16, x, y, pal, hflip, 0);
}


// One DMAC transfer, `words` 16-bit words, and a bounded spin on TE: a
// torn frame beats a dead console. CHCR bit 2 (interrupt enable) stays
// clear -- LoopyMSE asserts on it.
static void Dma(const uint8_t *src, uint32_t dst, unsigned words)
{
	uint32_t spin = 0;

	++stat_dmas;
	DMAC_SAR0 = (uint32_t) src;
	DMAC_DAR0 = dst;
	DMAC_TCR0 = (uint16_t) words;
	DMAC_CHCR0 = DMAC_CHCR_BLIT;
	while (!(DMAC_CHCR0 & DMAC_CHCR_TE) && spin < DMA_SPIN_MAX)
		++spin;
}

FB_RAMFUNC void LP_FbCopy2D(uint8_t *d, const uint8_t *s, unsigned w,
                            unsigned h, unsigned dstep, unsigned sstep)
{
	unsigned head, mid, tail;

	if (w == 0 || h == 0)
		return;
	if (w < 8) {
		while (h--) {
			unsigned i;

			for (i = 0; i < w; ++i)
				d[i] = s[i];
			d += dstep;
			s += sstep;
		}
		return;
	}
	if (((unsigned long) d ^ (unsigned long) s) & 3ul) {
		// Source and destination disagree mod 4 (a scrolled map window,
		// lp_scene_map.c): longwords read from the source's aligned
		// grid and shifted into place, a byte loop being four times
		// the cost on the SH-1 (no unaligned loads).
		while (h--) {
			uint8_t *dd = d;
			const uint8_t *ss = s;
			unsigned n = w, i;
			unsigned head = (unsigned) ((4ul - ((unsigned long) dd & 3ul)) & 3ul);

			for (i = 0; i < head && i < n; ++i)
				dd[i] = ss[i];
			dd += head;
			ss += head;
			n -= head;
			{
				unsigned k = (unsigned) ((unsigned long) ss & 3ul);   // 1..3: the source's offset
				const uint32_t *sw = (const uint32_t *) (const void *) (ss - k);
				uint32_t *dw = (uint32_t *) (void *) dd;
				unsigned words = n >> 2;
				unsigned sh = k * 8, rsh = 32 - sh;
				uint32_t a = sw[0];

				for (i = 0; i < words; ++i) {
					uint32_t b = sw[i + 1];

					dw[i] = (a << sh) | (b >> rsh);
					a = b;
				}
				dd += words * 4;
				ss += words * 4;
				n -= words * 4;
			}
			for (i = 0; i < n; ++i)
				dd[i] = ss[i];
			d += dstep;
			s += sstep;
		}
		return;
	}
	head = (unsigned) ((4ul - ((unsigned long) d & 3ul)) & 3ul);
	mid = (w - head) >> 2;
	tail = (w - head) & 3u;
	while (h--) {
		uint8_t *dd = d;
		const uint8_t *ss = s;
		unsigned i;

		for (i = 0; i < head; ++i)
			dd[i] = ss[i];
		dd += head;
		ss += head;
		{
			uint32_t *dw = (uint32_t *) (void *) dd;
			const uint32_t *sw = (const uint32_t *) (const void *) ss;

			for (i = 0; i + 4 <= mid; i += 4) {
				dw[i] = sw[i];
				dw[i + 1] = sw[i + 1];
				dw[i + 2] = sw[i + 2];
				dw[i + 3] = sw[i + 3];
			}
			for (; i < mid; ++i)
				dw[i] = sw[i];
		}
		dd += mid * 4;
		ss += mid * 4;
		for (i = 0; i < tail; ++i)
			dd[i] = ss[i];
		d += dstep;
		s += sstep;
	}
}

// Below this many bytes the DMA's setup and wait cost more than the
// CPU loop (PROFT=11: 4.5 us a transfer, 0.3 us a CPU byte).
#define DMA_COPY_MIN 24

LP_RAMFUNC void LP_DmaCopy(uint8_t *d, const uint8_t *s, unsigned n)
{
	if (n < DMA_COPY_MIN
	    || (((unsigned long) d | (unsigned long) s | n) & 1ul)) {
		LP_CopyEq(d, s, n);
		return;
	}
	while (n) {
		unsigned chunk = n > 2048u ? 2048u : n;

		Dma(s, (uint32_t) d, chunk / 2u);
		d += chunk;
		s += chunk;
		n -= chunk;
	}
}

// For the boot bench (PROFT=14): the page not showing, for the CPU to
// write into directly, and `reps` bands of `rows` row transfers of
// `w` bytes each, as the blit sends a narrow span.
uint8_t *LP_VideoBackPage(void)
{
	return (uint8_t *) &VDP.BITMAP_VRAM_8BIT[PAGE_VRAM_OFF(back_page)];
}

void LP_VideoBlitRowsBench(unsigned w, unsigned rows, unsigned reps)
{
	uint8_t *page = LP_VideoBackPage();

	while (reps--) {
		unsigned r, off = 100 * LP_FB_W + 64;

		for (r = 0; r < rows; ++r, off += LP_FB_W)
			Dma(framebuffer + off, (uint32_t) (page + off), w / 2);
	}
}

// For the boot bench (PROFT=11): `reps` transfers of `words` 16-bit
// words from the framebuffer into the page that is not showing, each
// waited for as the blit waits. The caller times it.
void LP_VideoDmaBench(unsigned words, unsigned reps)
{
	int page = back_page;

	while (reps--)
		Dma(framebuffer,
		    (uint32_t) &VDP.BITMAP_VRAM_8BIT[PAGE_VRAM_OFF(page)], words);
}

// A span at least this wide goes as one transfer of the whole band
// (eight rows, 2 KB) rather than eight row transfers: eight setups and
// spins against the bytes they would have saved.
#define BLIT_FULL_W 192

static void BlitToPage(int page)
{
	uint32_t pend = page_pending[page];
	unsigned band;

#ifdef LP_BLIT_ALL
	pend = BLIT_ALL;
#endif
	for (band = 0; band < FB_BANDS; ++band) {
		unsigned lo, hi, row, off;

#ifdef LP_PAGETEST_FAULT
		// PAGETEST=2: a band deliberately withheld, to prove the
		// test can fail before it is trusted.
		if (band == 5)
			continue;
#endif
		if (pend & (1u << band)) {
			// The backdrop under it moved: whole.
			lo = 0;
			hi = LP_FB_W;
		} else {
			// What differs between this frame and the one the
			// page holds: the hull of what either of them drew.
			lo = blit_lo[band];
			hi = blit_hi[band];
			if (page_lo[page][band] < lo)
				lo = page_lo[page][band];
			if (page_hi[page][band] > hi)
				hi = page_hi[page][band];
			if (lo >= hi)
				continue;
			// 16-bit transfers: even edges.
			lo &= ~1u;
			hi = (hi + 1u) & ~1u;
		}
		off = band * (FB_BAND * LP_FB_W);
		stat_blit += (hi - lo) * FB_BAND;
		if (hi - lo >= BLIT_FULL_W) {
			Dma(framebuffer + off,
			    (uint32_t) &VDP.BITMAP_VRAM_8BIT[PAGE_VRAM_OFF(page) + off],
			    FB_BAND * (LP_FB_W / 2));
			continue;
		}
		for (row = 0; row < FB_BAND; ++row, off += LP_FB_W)
			Dma(framebuffer + off + lo,
			    (uint32_t) &VDP.BITMAP_VRAM_8BIT[PAGE_VRAM_OFF(page)
			                                     + off + lo],
			    (hi - lo) / 2);
	}
	// The page now holds this frame: remember what it drew, and open
	// the record for the next one.
	//
	// The OTHER page has not seen these writes either. In play the
	// next frame's clear puts the backdrop back under them, so that
	// page owes nothing for them -- which is the assumption the first
	// version of this rested on, and a scene that draws once and then
	// keeps the surface breaks it: the opening's cards are drawn on
	// the frame they change and left alone after, so a card landed in
	// one page only and a Floopy Drive showed the new card and the
	// old one on alternate fields (2026-09-06; PAGETEST reddened on
	// the first card under LoopyMSE). So this frame's spans join the
	// other page's record as well. What that page will send is then
	// the hull of what it drew, what this frame drew and what it
	// draws itself -- in play very nearly the same rectangle.
	{
		int other = page ^ 1;

		for (band = 0; band < FB_BANDS; ++band) {
			page_lo[page][band] = blit_lo[band];
			page_hi[page][band] = blit_hi[band];
			if (blit_lo[band] < page_lo[other][band])
				page_lo[other][band] = blit_lo[band];
			if (blit_hi[band] > page_hi[other][band])
				page_hi[other][band] = blit_hi[band];
			blit_lo[band] = LP_FB_W;
			blit_hi[band] = 0;
		}
		page_mask[page] = blit_mask;
		page_mask[other] |= blit_mask;
		page_pending[page] = 0;
		blit_mask = 0;
	}
}

// --------------------------------------------------------------------------
// Setup and present
// --------------------------------------------------------------------------

void LP_VideoInit(void)
{
	unsigned i;

	LP_TRACE(0x10);

	VDP.SCREENPRIO = 0;
	VDP.BACKDROP_A = 0;
	VDP.BACKDROP_B = 0;

	// The BIOS wants a few fields with scanning off to detect the device.
	bios_vdpMode(CONTROL_MODE_NONE, 0);

	// Real hardware powers up with OAM full of DRAM garbage -- 127 random
	// sprites. LoopyMSE clears it, so skipping this is invisible in the
	// emulator and very visible on a console. Park every slot off-screen in
	// both axes (an X-only hide still costs the per-scanline fetch budget).
	for (i = 0; i < 0x80; ++i) {
		oam_shadow[i] = LP_OAM_HIDDEN;
		VDP.OAM[i] = LP_OAM_HIDDEN;
	}
	oam_dirty = 0;

	memset(pal_shadow, 0, sizeof pal_shadow);
	pal_dirty = 0;

	// Clear both maps to cell 0 in shadow and in VRAM (VRAM is DRAM garbage
	// at power-on too).
	memset(bg_shadow, 0, sizeof bg_shadow);
	for (i = 0; i < LP_BG_ROWS * LP_BG_COLS; ++i) {
		VDP.TILE_VRAM[BG0_MAP_W + i] = 0;
		VDP.TILE_VRAM[BG1_MAP_W + i] = 0;
	}
	bg_dirty[0] = bg_dirty[1] = 0;

	// Clear ALL char data. Two reasons. Real hardware powers up with tile
	// VRAM full of DRAM garbage, so anything not explicitly uploaded would
	// shimmer. And BG0's 16x16 tiles fetch char cells {N, N+1, N+8, N+9}:
	// an "empty" map cell (descriptor 0) still fetches cells 0, 1, 8 and 9,
	// so every cell of tile 0's quad must be genuinely transparent -- a
	// tile parked at cell 1 gets stamped, invisibly black, over the
	// top-right quadrant of every empty BG0 cell on screen, covering
	// whatever sits on lower-priority layers. (Found the hard way.)
	for (i = 0; i < (0x8000 - CHAR_BASE_W); ++i)
		VDP.TILE_VRAM[CHAR_BASE_W + i] = 0;

	LP_TRACE(0x11);

	// Set the video mode BEFORE programming the BG/OBJ registers:
	// bios_vdpMode() reprograms the VDP and tramples whatever was written
	// first. (Found the hard way: BG_CTRL written before this call came
	// back with 16px BG1 tiles, and loopy-shamus never noticed because it
	// uses no BG layer.)
	// Scan both device types: the input backend auto-detects which is
	// attached (XN-110 mouse or pad) from the presence bit.
	bios_vdpMode(CONTROL_MODE_GAMEPAD | CONTROL_MODE_MOUSE,
	             LP_FB_H == 240 ? VIDEO_HEIGHT_240P : VIDEO_HEIGHT_224P);

	// Every register written explicitly rather than inherited from whatever
	// the BIOS left behind; inheriting renders on one machine and not on
	// another.
	//
	// BG_CTRL: split maps, 64x32, BG0 4bpp, 8px tiles on both layers.
	// (b0 shared, b1-2 map size 1 = 64x32, b3 bg0_8bit, b4-5 ts1, b6-7 ts0.)
	VDP.BG_CTRL = (uint16_t) ((1u << 1) | BG_TILESIZE(0, 0));
	// Cell palslot s selects palette bank s directly on both layers
	// (the ending's chest scene re-points BG1's through LP_BgSubpal()).
	bg_subpal_shadow[0] = bg_subpal_shadow[1] = OBJ_SUBPAL(0, 1, 2, 3);
	VDP.BG_SUBPAL[0] = bg_subpal_shadow[0];
	VDP.BG_SUBPAL[1] = bg_subpal_shadow[1];
	// OBJ: 4bpp, both engines' char windows at the shared char base, no
	// OAM split -- the ending's chest scene reconfigures both through
	// LP_ObjConfig() and puts them back.
	obj_ctrl_shadow = OBJ_FORMAT_4BPP;
	obj_subpal_shadow[0] = obj_subpal_shadow[1] = OBJ_SUBPAL(0, 1, 2, 3);
	obj_dirty = 0;
	VDP.OBJ_CTRL = obj_ctrl_shadow;
	VDP.OBJ_SUBPAL[0] = obj_subpal_shadow[0];
	VDP.OBJ_SUBPAL[1] = obj_subpal_shadow[1];
	VDP.CHARBASE = 0;
	tile_later_n = 0;

	VDP.BG_SCROLL[0] = 0;
	VDP.BG_SCROLL[1] = 0;
	VDP.BG_SCROLL[2] = 0;
	VDP.BG_SCROLL[3] = 0;
	bg0_scrollx = bg0_scrolly = 0;
	bg1_scrollx = bg1_scrolly = 0;
	scroll_dirty = 0;

	// BM0: the double-buffered playfield framebuffer.
#ifdef LP_HAVE_FB
	DirtyReset();
	dirty_all = 1;
	LP_FbClear();
#endif
	VDP.BM_SCROLLX[0] = 0;
	VDP.BM_SCROLLY[0] = PAGE_SCROLLY(0);
	VDP.BM_SCREENX[0] = 0;
	VDP.BM_SCREENY[0] = 0;
	VDP.BM_WIDTH[0] = LP_FB_W - 1;
	VDP.BM_HEIGHT[0] = LP_FB_H - 1;
	VDP.BM_CTRL = BM_MODE_8BPP_SHARED;
	VDP.BM_SUBPAL = BM_SUBPAL(0, 0, 0, 0);
	back_page = 1;
	sys_setDmaEnabled(true);

	VDP.BLEND = BLEND_MATH;
	VDP.SCREENPRIO = BLEND_MATH_ADD | SCREEN_A_ENABLE
	               | PRIORITY_BM_A | PRIORITY_BG0_A | PRIORITY_OBJ0_A;
	VDP.LAYER_CTRL = LAYER_SCREEN(LAYER_SCREEN_A, LAYER_SCREEN_A,
	                              LAYER_SCREEN_A, LAYER_SCREEN_A)
	               | LAYER_ENABLE_BG0 | LAYER_ENABLE_BG1
	               | LAYER_ENABLE_OBJ0 | LAYER_ENABLE_OBJ1
	               | LAYER_ENABLE_BM0;

	LP_TRACE(0x12);
}

static void PublishBg(unsigned bg, uint32_t base_w)
{
	uint32_t dirty = bg_dirty[bg];
	unsigned row;

	for (row = 0; dirty; ++row, dirty >>= 1) {
		volatile uint16_t *d;
		const uint16_t *s;
		unsigned i;

		if (!(dirty & 1))
			continue;
		d = &VDP.TILE_VRAM[base_w + row * LP_BG_COLS];
		s = bg_shadow[bg][row];
		for (i = 0; i < LP_BG_COLS; ++i)
			d[i] = s[i];
	}
	bg_dirty[bg] = 0;
}

// The present in two halves, so a profile can time the DMA blit apart
// from the vblank wait: LoopyMSE completes a DMA transfer in zero
// cycles, the console's DMAC moves 57 KB a word at a time over the
// bus while the CPU spins on TE (BlitToPage), and only a reading on
// the console can say what that costs.
void LP_VideoBlit(void)
{
#ifndef LP_HAVE_FB
	return;   // no framebuffer in this build
#else
	if (snes_mode)
		return;   // no framebuffer in this mode
#ifdef LP_DIRTYTEST
	// A writer somewhere did not declare what it touched, so the
	// partial clear is leaving its pixels behind. Say so, everywhere,
	// for the rest of the run.
	if (dirty_fault) {
		pal_shadow[0x03] = RGB555(31, 0, 0);
		pal_dirty = 1;
		memset(framebuffer, 0x03, LP_FB_W * 4);
		LP_FbTouch(0, 0, LP_FB_W, 4);
	}
#endif

	// Blit the composed frame into the page that is not being scanned
	// out, during active display; the flip happens inside blanking
	// (LP_VideoFlip).
	BlitToPage(back_page);
#ifdef LP_PAGETEST
	// The page must now equal the framebuffer, every byte: a band the
	// mask left out is a writer that did not declare itself. Once
	// wrong, red rows 4-7 for the rest of the run (rows 0-3 are
	// DIRTYTEST's, so both can show at once).
	if (!page_fault) {
		const volatile uint8_t *v =
		    &VDP.BITMAP_VRAM_8BIT[PAGE_VRAM_OFF(back_page)];
		unsigned i;

		for (i = 0; i < (unsigned) (LP_FB_W * LP_FB_H); ++i)
			if (v[i] != framebuffer[i]) {
				page_fault = 1;
				page_fault_at = i;
				page_fault_val = v[i];
				break;
			}
	}
	if (page_fault) {
		// Rows 4-7 red; on row 5 a white bar 8 px per band of the
		// first offending byte, on row 6 one as long as its column,
		// on row 7 one as long as the page's byte there (the value).
		pal_shadow[0x03] = RGB555(31, 0, 0);
		pal_dirty = 1;
		memset(framebuffer + LP_FB_W * 4, 0x03, LP_FB_W * 4);
		memset(framebuffer + LP_FB_W * 5, 0x0F,
		       (page_fault_at / (LP_FB_W * FB_BAND)) * 8u + 1u);
		memset(framebuffer + LP_FB_W * 6, 0x0F,
		       page_fault_at % LP_FB_W + 1u);
		memset(framebuffer + LP_FB_W * 7, 0x0F,
		       (unsigned) page_fault_val + 1u);
		LP_FbTouch(0, 4, LP_FB_W, 4);
		BlitToPage(back_page);
	}
#endif
#endif
}

static void Publish(void);

void LP_VideoFlip(void)
{
	// bios_vsync() also refreshes biosvar_gamepad, and it is the frame sync
	// that works on real hardware -- the vblank IRQ1 does not fire there.
	//
	// Known cost, accepted for now: the BIOS blocks interrupts for long
	// stretches inside this wait, which merges ITU1 ticks on real hardware.
	// loopy-maniac's answer (read a free-running ITU2 delta instead of
	// counting interrupts) comes in with the fidelity milestone; under
	// LoopyMSE tick counting is exact. The console log (lp_conlog.c) times
	// everything but this wait for that reason.
	LP_ConLogVsyncCall();
	bios_vsync();
	LP_ConLogVsyncReturn();
	Publish();
}

// Everything staged, into the VDP: inside the blank.
LP_RAMFUNC static void Publish(void)
{
	unsigned i;

	if (snes_mode) {
		// Chars first: the maps and OAM published below may refer to
		// them.
		LP_TileFlush();
		LP_BitmapFlush();
		if (bm_dirty) {
			for (i = 0; i < 4; ++i) {
				VDP.BM_SCROLLX[i] = bm_shadow[i].sx;
				VDP.BM_SCROLLY[i] = bm_shadow[i].sy;
				VDP.BM_SCREENX[i] = bm_shadow[i].px;
				VDP.BM_SCREENY[i] = bm_shadow[i].py;
				VDP.BM_WIDTH[i] = bm_shadow[i].w;
				VDP.BM_HEIGHT[i] = bm_shadow[i].h;
			}
			bm_dirty = 0;
		}
		if (disp_dirty) {
			VDP.BLEND = disp_blend;
			VDP.LAYER_CTRL = disp_layer;
			VDP.SCREENPRIO = disp_prio;
			VDP.BACKDROP_A = disp_backdrop;
			disp_dirty = 0;
		}
		goto common;
	}

	// ~39 blank lines. Everything below is bounded well inside that: worst
	// case is 2 KB of map rows + 512 B palette + 512 B OAM + one 16-bit
	// page-flip store.
	VDP.BM_SCROLLY[0] = (uint16_t) ((PAGE_SCROLLY(back_page) + fb_display_shift) & 511);
	if (!aux_on)
		back_page ^= 1;
	if (aux_dirty) {
		// BM1 under BM0 (the pair's lower index draws on top): the ring's
		// rows at the screen rows asked, scrolled by the ring column
		// the split canvas: data_y = ((y + scrolly - screeny) & 255) |
		// (scrolly & 0x100), so screen row screen_y reads ring row
		// aux_scroll_y and the ring wraps within the upper half; page 0
		// (scrolly 0) wraps within the lower
		VDP.BM_CTRL = (uint16_t) (aux_on ? BM_MODE_8BPP_VSPLIT : BM_MODE_8BPP_SHARED);
		VDP.BM_SCROLLX[1] = (uint16_t) aux_scroll;
		VDP.BM_SCROLLY[1] = (uint16_t) (AUX_ROW0 | aux_scroll_y);
		VDP.BM_SCREENX[1] = 0;
		VDP.BM_SCREENY[1] = (uint16_t) aux_screen_y;
		VDP.BM_WIDTH[1] = LP_FB_W - 1;
		VDP.BM_HEIGHT[1] = (uint16_t) (aux_rows - 1);
		VDP.LAYER_CTRL = (uint16_t) (aux_on ? (VDP.LAYER_CTRL | LAYER_ENABLE_BM1)
		                                    : (VDP.LAYER_CTRL & ~LAYER_ENABLE_BM1));
		aux_dirty = 0;
	}

common:
	if (scroll_dirty) {
		VDP.BG_SCROLL[0] = bg0_scrollx;
		VDP.BG_SCROLL[1] = bg0_scrolly;
		VDP.BG_SCROLL[2] = bg1_scrollx;
		VDP.BG_SCROLL[3] = bg1_scrolly;
		scroll_dirty = 0;
	}

	PublishBg(0, BG0_MAP_W);
	PublishBg(1, BG1_MAP_W);

	if (pal_dirty) {
		for (i = 0; i < 0x100; ++i)
			VDP.PALETTE[i] = pal_shadow[i];
		pal_dirty = 0;
	}

	if (obj_dirty) {
		VDP.OBJ_CTRL = obj_ctrl_shadow;
		VDP.OBJ_SUBPAL[0] = obj_subpal_shadow[0];
		VDP.OBJ_SUBPAL[1] = obj_subpal_shadow[1];
		VDP.BG_SUBPAL[0] = bg_subpal_shadow[0];
		VDP.BG_SUBPAL[1] = bg_subpal_shadow[1];
		obj_dirty = 0;
	}

	if (oam_dirty) {
		for (i = 0; i < 0x80; ++i)
			VDP.OAM[i] = oam_shadow[i];
		oam_dirty = 0;
	}

	if (tile_later_n) {
		LP_TileUpload4(tile_later[0].cell, tile_later[0].src,
		               tile_later[0].n);
		--tile_later_n;
		for (i = 0; i < tile_later_n; ++i)
			tile_later[i] = tile_later[i + 1];
	}
	LP_ConLogFlipEnd();
}

void LP_VideoPresent(void)
{
#ifdef LP_PIPELINE
	// A queued frame goes out first: the clock interrupt only publishes
	// a queued frame, so it never publishes alongside this one.
	LP_VideoWaitQueued();
#endif
	LP_VideoBlit();
	LP_VideoFlip();
}


// --------------------------------------------------------------------------
// SNES picture mode (lp_video.h)
// --------------------------------------------------------------------------

void LP_VideoSnesMode(void)
{
	unsigned i;

	snes_mode = 1;
	// Init time: nothing is on screen yet, so the registers go straight
	// to the chip.
	VDP.LAYER_CTRL = 0;
	VDP.BG_CTRL = (uint16_t) (BG_LAYOUT_64X32_SPLIT | BG0_FORMAT_8BPP | BG_TILESIZE(0, 0));
	VDP.CHARBASE = 0;
	VDP.BM_CTRL = BM_MODE_8BPP_VSPLIT;
	VDP.BM_SUBPAL = 0;
	for (i = 0; i < 4; ++i) {
		bm_shadow[i].sx = 0;
		bm_shadow[i].sy = 0;
		bm_shadow[i].px = 0;
		bm_shadow[i].py = 0;
		bm_shadow[i].w = LP_SCREEN_W - 1;
		bm_shadow[i].h = LP_SCREEN_H - 1;
		VDP.BM_COL_LATCH[i] = 0;
	}
	bm_dirty = 1;
	// Bitmap VRAM powers up as garbage too.
	for (i = 0; i < 0x10000u; ++i)
		VDP.BITMAP_VRAM[i] = 0;
	disp_layer = 0;
	disp_prio = 0;
	disp_blend = BLEND_B_OVER_A;
	disp_backdrop = 0;
	disp_dirty = 1;
	for (i = 0; i < QSLOTS; ++i)
		tq_n[i] = tq_used[i] = bq_n[i] = bq_used[i] = 0;
	qlive = 0;
}

void LP_VideoDisplay(uint16_t layer_ctrl, uint16_t screenprio, uint16_t blend)
{
	if (disp_layer == layer_ctrl && disp_prio == screenprio && disp_blend == blend)
		return;
	disp_layer = layer_ctrl;
	disp_prio = screenprio;
	disp_blend = blend;
	disp_dirty = 1;
}

void LP_BackdropA(uint16_t rgb555)
{
	if (disp_backdrop == rgb555)
		return;
	disp_backdrop = rgb555;
	disp_dirty = 1;
}

LP_RAMFUNC void LP_BmLayer(unsigned bm, uint16_t scrollx, uint16_t scrolly, uint16_t screenx,
                uint16_t screeny, uint16_t width, uint16_t height)
{
	bm &= 3;
	if (bm_shadow[bm].sx == scrollx && bm_shadow[bm].sy == scrolly && bm_shadow[bm].px == screenx
	    && bm_shadow[bm].py == screeny && bm_shadow[bm].w == width && bm_shadow[bm].h == height)
		return;
	bm_shadow[bm].sx = scrollx;
	bm_shadow[bm].sy = scrolly;
	bm_shadow[bm].px = screenx;
	bm_shadow[bm].py = screeny;
	bm_shadow[bm].w = width;
	bm_shadow[bm].h = height;
	bm_dirty = 1;
}

LP_RAMFUNC static void TqFlush(unsigned q)
{
	unsigned e, used = 0;

	for (e = 0; e < tq_n[q]; ++e) {
		volatile uint16_t *d = &VDP.TILE_VRAM[CHAR_BASE_W + (tq_off[q][e] >> 1)];
		const uint16_t *s = (const uint16_t *) (const void *) (tq_data[q] + used);
		unsigned words = tq_len[q][e] >> 1, i;

		for (i = 0; i < words; ++i)
			d[i] = s[i];
		used += tq_len[q][e];
	}
	tq_n[q] = 0;
	tq_used[q] = 0;
}

LP_RAMFUNC void LP_TileFlush(void)
{
	TqFlush(qlive);
}

LP_RAMFUNC void LP_TileQueue(unsigned off, const uint8_t *src, unsigned n)
{
	unsigned q;

	n &= ~1u;
	if (tq_n[qlive] == TQ_SM || tq_used[qlive] + n > TQ_SB)
		QueueFull(1);
	q = qlive;
	LP_CopyEq(tq_data[q] + tq_used[q], src, n);
	tq_off[q][tq_n[q]] = (uint16_t) off;
	tq_len[q][tq_n[q]] = (uint16_t) n;
	++tq_n[q];
	tq_used[q] += n;
}

// Bitmap writes are staged too: a HUD cell or the wave strip drawn during
// active display would show a frame before the registers and maps that go
// with it (LoopyMSE screenshots showed it). Queued up to BQ_BYTES, written
// in the blank; a bigger burst (a whole image after a screen load, drawn
// while the picture is black) is written at once.
static void BmWrite(unsigned off, const uint8_t *src, unsigned n)
{
	LP_DmaCopy((uint8_t *) &VDP.BITMAP_VRAM_8BIT[off], src, n);
}

static void BmFill(unsigned off, uint8_t v, unsigned n)
{
	volatile uint8_t *d = &VDP.BITMAP_VRAM_8BIT[off];
	unsigned i;

	for (i = 0; i < n; ++i)
		d[i] = v;
}

LP_RAMFUNC static void BqFlush(unsigned q)
{
	unsigned e, used = 0;

	for (e = 0; e < bq_n[q]; ++e) {
		if (bq_fill[q][e]) {
			BmFill(bq_off[q][e], bq_data[q][used], bq_len[q][e]);
			used += 1;
		} else {
			BmWrite(bq_off[q][e], bq_data[q] + used, bq_len[q][e]);
			used += bq_len[q][e];
		}
		used = (used + 3u) & ~3u;
	}
	bq_n[q] = 0;
	bq_used[q] = 0;
}

LP_RAMFUNC void LP_BitmapFlush(void)
{
	BqFlush(qlive);
}

// A live half full (tq 1 = the char queue, 0 = the bitmap queue), or a
// burst written at once: under PIPELINE the committed frame goes out
// first, so that VRAM is written in frame order.
static void QueueFull(int tq)
{
#ifdef LP_PIPELINE
	LP_VideoWaitQueued();
#endif
	if (tq)
		TqFlush(qlive);
	else
		BqFlush(qlive);
}

LP_RAMFUNC void LP_BitmapPut(unsigned off, const uint8_t *src, unsigned n)
{
	unsigned q;

	if (n > BQ_SB / 2) {
#ifdef LP_PIPELINE
		LP_VideoWaitQueued();
#endif
		BmWrite(off, src, n);
		return;
	}
	if (bq_n[qlive] == BQ_SM || bq_used[qlive] + n > BQ_SB)
		QueueFull(0);
	q = qlive;
	LP_CopyEq(bq_data[q] + bq_used[q], src, n);
	bq_off[q][bq_n[q]] = off;
	bq_len[q][bq_n[q]] = (uint16_t) n;
	bq_fill[q][bq_n[q]] = 0;
	++bq_n[q];
	bq_used[q] = (bq_used[q] + n + 3u) & ~3u;
}

LP_RAMFUNC void LP_BitmapFill(unsigned off, uint8_t v, unsigned n)
{
	unsigned q;

	if (bq_n[qlive] == BQ_SM || bq_used[qlive] + 4 > BQ_SB)
		QueueFull(0);
	q = qlive;
	bq_data[q][bq_used[q]] = v;
	bq_off[q][bq_n[q]] = off;
	bq_len[q][bq_n[q]] = (uint16_t) n;
	bq_fill[q][bq_n[q]] = 1;
	++bq_n[q];
	bq_used[q] += 4;
}

#ifdef LP_PIPELINE
// PIPELINE=1 (lp_video.h): a frame staged by the main loop is published
// at the next blank by the clock interrupt, while the main loop already
// runs the next game frame, instead of the main loop waiting in
// bios_vsync(). VCOUNT reads $1D9-$1FF below the picture (224 of 263
// lines; LoopyAttorney's OAM pokes from its clock interrupt rely on the
// same reading). A blank is 39 lines, 2.48 ms, so the 2 ms interrupt
// lands in every one; it publishes when it lands early enough for the
// publish to end inside it (about 0.5 ms, 8 lines), and when the staged
// uploads are small, so it never holds the interrupt long. Otherwise the
// main loop publishes at the next blank before it stages more.
#define VC_BLANK0   0x1D9u     // the first line below the picture
#define VC_EARLY    0x1EEu     // the last at which a publish ends in the blank
// Staged tile and bitmap bytes the interrupt takes (more, and the main loop
// publishes in the next blank instead): about 3 cycles a byte by the
// console's DMA, so 4 KB is 0.75 ms, and with the longest wait below the
// interrupt stays near 1.3 ms of its 2.
#define PIPE_ISR_BYTES 4096u
// The interrupt comes every 2 ms, about 31 lines, so it lands in the early
// part of a blank ($1D9-$1EE, 22 lines) only seven times in ten. When it
// lands in the last 9 lines of the picture ($D7-$DF), the next one would
// come after $1EE: this one waits for the blank instead (at most 9 lines,
// 0.57 ms, so the interrupt stays well inside its 2 ms) and publishes
// there. Between the two, nearly every blank gets its publish.
#define VC_SPIN0    0x0D7u     // the first picture line worth waiting from
#define VC_LAST     0x0DFu     // the picture's last line

static volatile uint8_t pipe_pending, pipe_main;
static volatile uint32_t pipe_fields;
static uint8_t pipe_was_blank;
// A frame went out in this blank already: one a blank, as on the SNES. A
// frame that is quick to make (the title's, about 1.4 ms) could otherwise
// be published twice in one blank's early lines, and the game ran ahead of
// the screen (1.45 game frames a field on the title). Cleared whenever the
// interrupt or the main loop sees a picture line.
static volatile uint8_t pipe_done_blank;

static inline int InBlank(unsigned v)
{
	return v >= VC_BLANK0 && v <= 0x1FFu;
}

// The committed frame (LP_VideoQueue): what it changed, copied out of the
// live shadows, which the next frame's conversion goes on writing at once;
// its uploads are the queues' other half. The interrupt or the main loop
// publishes it from here (PublishSnap). So the main loop waits only to
// commit a frame while the last is still out, not to start converting one.
#define SNAP_ROWS 16u
static struct {
	uint8_t pal, oam, obj, scroll, disp, bm;   // what the frame changed
	uint16_t pal_v[0x100];
	uint32_t oam_v[0x80];
	uint16_t obj_ctrl, obj_subpal[2], bg_subpal[2];
	uint16_t scr[4];
	uint16_t blend, layer, prio, backdrop;
	struct {
		uint16_t sx, sy, px, py, w, h;
	} bm_v[4];
	unsigned rows;
	uint8_t row_bg[SNAP_ROWS], row_y[SNAP_ROWS];
	uint16_t row_v[SNAP_ROWS][LP_BG_COLS];
} snap;

#ifdef LP_OAMDUMP
// OAMDUMP=F builds: the last snapshot publish's VCOUNT at its start and
// end, and the char and bitmap bytes it wrote (lp_oamdump.c reports them).
uint16_t lp_pub_vc0, lp_pub_vc1, lp_pub_bytes;
#endif

LP_RAMFUNC static void PublishSnap(void)
{
	unsigned i, r, q = qlive ^ 1u;   // the committed half

#ifdef LP_OAMDUMP
	lp_pub_vc0 = (uint16_t) (VDP.VCOUNT & 0x1FFu);
	lp_pub_bytes = (uint16_t) (tq_used[q] + bq_used[q]);
#endif
	// Chars first: the maps and OAM below may refer to them.
	TqFlush(q);
	BqFlush(q);
	if (snap.bm) {
		for (i = 0; i < 4; ++i) {
			VDP.BM_SCROLLX[i] = snap.bm_v[i].sx;
			VDP.BM_SCROLLY[i] = snap.bm_v[i].sy;
			VDP.BM_SCREENX[i] = snap.bm_v[i].px;
			VDP.BM_SCREENY[i] = snap.bm_v[i].py;
			VDP.BM_WIDTH[i] = snap.bm_v[i].w;
			VDP.BM_HEIGHT[i] = snap.bm_v[i].h;
		}
		snap.bm = 0;
	}
	if (snap.disp) {
		VDP.BLEND = snap.blend;
		VDP.LAYER_CTRL = snap.layer;
		VDP.SCREENPRIO = snap.prio;
		VDP.BACKDROP_A = snap.backdrop;
		snap.disp = 0;
	}
	if (snap.scroll) {
		for (i = 0; i < 4; ++i)
			VDP.BG_SCROLL[i] = snap.scr[i];
		snap.scroll = 0;
	}
	for (r = 0; r < snap.rows; ++r) {
		volatile uint16_t *d = &VDP.TILE_VRAM[(snap.row_bg[r] ? BG1_MAP_W : BG0_MAP_W) +
		                                      snap.row_y[r] * LP_BG_COLS];

		for (i = 0; i < LP_BG_COLS; ++i)
			d[i] = snap.row_v[r][i];
	}
	snap.rows = 0;
	if (snap.pal) {
		for (i = 0; i < 0x100; ++i)
			VDP.PALETTE[i] = snap.pal_v[i];
		snap.pal = 0;
	}
	if (snap.obj) {
		VDP.OBJ_CTRL = snap.obj_ctrl;
		VDP.OBJ_SUBPAL[0] = snap.obj_subpal[0];
		VDP.OBJ_SUBPAL[1] = snap.obj_subpal[1];
		VDP.BG_SUBPAL[0] = snap.bg_subpal[0];
		VDP.BG_SUBPAL[1] = snap.bg_subpal[1];
		snap.obj = 0;
	}
	if (snap.oam) {
		for (i = 0; i < 0x80; ++i)
			VDP.OAM[i] = snap.oam_v[i];
		snap.oam = 0;
	}
#ifdef LP_OAMDUMP
	lp_pub_vc1 = (uint16_t) (VDP.VCOUNT & 0x1FFu);
#endif
	LP_ConLogFlipEnd();
}

// A frame whose changed map rows do not fit the snapshot (a screen load):
// out from the live shadows at the next blank, as without the pipeline.
static void PublishLiveAtBlank(void)
{
	pipe_main = 1;
	for (;;) {
		unsigned v = VDP.VCOUNT & 0x1FFu;

		if (!InBlank(v))
			pipe_done_blank = 0;
		else if (v <= VC_EARLY && !pipe_done_blank)
			break;
	}
	Publish();
	pipe_done_blank = 1;
	pipe_main = 0;
}

void LP_VideoQueue(void)
{
	unsigned bg, r, row, i, n = 0;
	uint32_t d;

	// The last frame must be out before this one takes the snapshot.
	LP_VideoWaitQueued();
	for (bg = 0; bg < 2; ++bg)
		for (d = bg_dirty[bg]; d; d &= d - 1u)
			++n;
	if (!snes_mode || n > SNAP_ROWS) {
		PublishLiveAtBlank();
		return;
	}
	for (r = 0, bg = 0; bg < 2; ++bg) {
		for (row = 0, d = bg_dirty[bg]; d; ++row, d >>= 1) {
			if (!(d & 1u))
				continue;
			snap.row_bg[r] = (uint8_t) bg;
			snap.row_y[r] = (uint8_t) row;
			memcpy(snap.row_v[r], bg_shadow[bg][row], sizeof snap.row_v[r]);
			++r;
		}
		bg_dirty[bg] = 0;
	}
	snap.rows = r;
	if (pal_dirty) {
		memcpy(snap.pal_v, pal_shadow, sizeof snap.pal_v);
		snap.pal = 1;
		pal_dirty = 0;
	}
	if (oam_dirty) {
		memcpy(snap.oam_v, oam_shadow, sizeof snap.oam_v);
		snap.oam = 1;
		oam_dirty = 0;
	}
	if (obj_dirty) {
		snap.obj_ctrl = obj_ctrl_shadow;
		snap.obj_subpal[0] = obj_subpal_shadow[0];
		snap.obj_subpal[1] = obj_subpal_shadow[1];
		snap.bg_subpal[0] = bg_subpal_shadow[0];
		snap.bg_subpal[1] = bg_subpal_shadow[1];
		snap.obj = 1;
		obj_dirty = 0;
	}
	if (scroll_dirty) {
		snap.scr[0] = bg0_scrollx;
		snap.scr[1] = bg0_scrolly;
		snap.scr[2] = bg1_scrollx;
		snap.scr[3] = bg1_scrolly;
		snap.scroll = 1;
		scroll_dirty = 0;
	}
	if (disp_dirty) {
		snap.blend = disp_blend;
		snap.layer = disp_layer;
		snap.prio = disp_prio;
		snap.backdrop = disp_backdrop;
		snap.disp = 1;
		disp_dirty = 0;
	}
	if (bm_dirty) {
		for (i = 0; i < 4; ++i) {
			snap.bm_v[i].sx = bm_shadow[i].sx;
			snap.bm_v[i].sy = bm_shadow[i].sy;
			snap.bm_v[i].px = bm_shadow[i].px;
			snap.bm_v[i].py = bm_shadow[i].py;
			snap.bm_v[i].w = bm_shadow[i].w;
			snap.bm_v[i].h = bm_shadow[i].h;
		}
		snap.bm = 1;
		bm_dirty = 0;
	}
	// The filled half is the committed one now; the other went out with
	// the last frame. Everything is written before the interrupt may see
	// the flag.
	qlive ^= 1u;
	__asm__ volatile ("" ::: "memory");
	pipe_pending = 1;
}

void LP_VideoBlankTick(void)
{
	unsigned v = VDP.VCOUNT & 0x1FFu;
	int b = InBlank(v);

	if (b && !pipe_was_blank)
		++pipe_fields;
	pipe_was_blank = (uint8_t) b;
	if (!b)
		pipe_done_blank = 0;
	if (!pipe_pending || pipe_main || tq_used[qlive ^ 1u] + bq_used[qlive ^ 1u] > PIPE_ISR_BYTES)
		return;
	if (!b && v >= VC_SPIN0 && v <= VC_LAST) {
		// Just before the blank, with no later tick early enough in it.
		do
			v = VDP.VCOUNT & 0x1FFu;
		while (v >= VC_SPIN0 && v <= VC_LAST);
		b = InBlank(v);
		if (b) {
			++pipe_fields;
			pipe_was_blank = 1;
		}
	}
	if (b && v <= VC_EARLY && !pipe_done_blank) {
		PublishSnap();
		pipe_pending = 0;
		pipe_done_blank = 1;
	}
}

void LP_VideoWaitQueued(void)
{
	if (!pipe_pending)
		return;
	pipe_main = 1;   // the interrupt leaves it to this loop from here
	while (pipe_pending) {
		unsigned v = VDP.VCOUNT & 0x1FFu;

		if (!InBlank(v))
			pipe_done_blank = 0;
		else if (v <= VC_EARLY && !pipe_done_blank) {
			PublishSnap();
			pipe_pending = 0;
			pipe_done_blank = 1;
		}
	}
	pipe_main = 0;
}

uint32_t LP_VideoFields(void)
{
	return pipe_fields;
}
#endif
