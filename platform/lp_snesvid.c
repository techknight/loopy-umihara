// Umihara Kawase for the Casio Loopy
// Copyright (C) 2026 Derek Quenneville
// SPDX-License-Identifier: GPL-2.0-or-later
//
// The SNES picture on the Loopy VDP. Reads the PPU state the translated
// game leaves at the frame hook (src/snes/io.h: VRAM, CGRAM, OAM, registers,
// the HDMA tables in work RAM) and stages Loopy layers through lp_video.h,
// following docs/video-design.md section 9. The definition of the picture
// is the reference renderer src/snes/ppu_render.c; `umhost vidcmp` compares
// the two pixel for pixel (host/lp_video_host.c models the Loopy VDP).
//
//   SNES, back to front    Loopy                            screen
//   backdrop (CGRAM 0)     BACKDROP_A                       A
//   BG2, all cells         bitmap 0: an 8bpp screen image   A
//   BG1 priority 0         BG0: 8bpp chars (tile, palette)  A
//   OBJ priority 0-2       OBJ1                             A
//   BG1 priority 1         BG1: 4bpp cells, cell bit 11     B
//   OBJ priority 3         OBJ0 at depth 2                  B
//   BG3, all cells         bitmap 2: screen image;          B
//                          bitmap 3: one moving band
// BLEND = 4 lays screen B over screen A. Palette 1:1 with CGRAM.
//
// Work per frame follows what changed: the VRAM pages the game wrote
// (um_vram_dirty), CGRAM writes, the per-line HDMA values, OAM. A frame in
// forced blank does nothing but black the palette; the first frame after
// it rebuilds everything (the game loads screens in forced blank,
// docs/video-design.md sec. 7).

#include <string.h>
#ifdef UM_HOST
#include <stdio.h>
#include <stdlib.h>
#endif

#include "lp_platform.h"
#include "lp_video.h"
#include "lp_snesvid.h"

#include "snes/bus.h"
#include "snes/hand.h"
#include "snes/io.h"
#include "snes/ppu_render.h"
#include "snes/run.h"

// Profile markers (PROFILE=1 builds, platform/lp_main.c LP_ProfTick): part
// k of the frame's conversion.
#define VPROF(k) UM_PROF_SET(0x3E0 + (k))

#ifdef UM_HOST
#undef LP_RAMFUNC
#define LP_RAMFUNC
#endif

// Host diagnostics (-DSV_DEBUG): what makes the bitmap layers draw.
#ifdef SV_DEBUG
#include <stdio.h>
#define DBG(...) do { if (um_frame >= 2050 && um_frame < 2070) fprintf(stderr, __VA_ARGS__); } while (0)
#else
#define DBG(...) ((void) 0)
#endif

#define W 256u
#define H 224u

int lp_snesvid_wave_steady = 1;
lp_sv_stats_t lp_sv_stats;

// Loopy register values (LoopyMSE video.cpp / render.cpp).
#define LAYER_BG0 0x0001u
#define LAYER_BG1 0x0002u
#define LAYER_BM0 0x0004u
#define LAYER_BM2 0x0010u
#define LAYER_BM3 0x0020u
#define LAYER_OBJ0 0x0040u
#define LAYER_OBJ1 0x0080u
// Bitmap pair 0 -> A, pair 1 -> B, OBJ0 -> B, OBJ1 -> A.
#define LAYER_SCREENS ((2u << 8) | (1u << 10) | (1u << 12) | (2u << 14))
// Bitmaps: pair 0 low; BG0 above the bitmaps; OBJ0 at depth 2 (above BG1,
// below the bitmaps); outputs A and B on.
#define SCREENPRIO_SV (0x01u | 0x02u | (2u << 2) | 0x20u | 0x40u)
#define BLEND_SV 4u

// OBJ chars live in cell window 6 (cells 1536-1791) for both engines; BG1
// chars below it.
#define OBJ_WIN 6u
#define BG_CELLS_END (OBJ_WIN * 256u)

// --- tables ------------------------------------------------------------------

// nib[b]: plane byte b (bit 7 = pixel 0) spread to eight nibbles, pixel x
// in bit 0 of nibble x, nibble 0 in bits 31-28. OR four of them shifted by
// the plane number and each nibble is a pixel's colour.
static uint32_t nib[256];
// A halfword read where the bytes are known even-aligned (the map copies).
typedef uint16_t __attribute__((may_alias)) um_sv_u16a;

// The little-endian (SNES order) word at an even address, one load: the
// SH-1 is big-endian, and swaps a halfword's bytes in one instruction.
static inline unsigned Le16At(const uint8_t *p)
{
	unsigned h = *(const um_sv_u16a *) (const void *) p;

#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
	return __builtin_bswap16((uint16_t) h);
#else
	return h;
#endif
}
static uint8_t scale[16][32];

static void Tables(void)
{
	unsigned b, x, c;

	for (b = 0; b < 256; ++b) {
		uint32_t v = 0;

		for (x = 0; x < 8; ++x)
			if ((b >> (7 - x)) & 1)
				v |= 1ul << (28 - 4 * x);
		nib[b] = v;
	}
	for (b = 0; b < 16; ++b)
		for (c = 0; c < 32; ++c)
			scale[b][c] = (uint8_t) ((c * b) / 15);
}

// Byte compare and copy that stay in the caller (libc's run from the
// cartridge on the Loopy, three bus cycles an opcode). Both run over
// equally aligned buffers nearly always (map shadows, tile pages, the
// HDMA signature), so they move a longword a step where the two agree
// modulo four and a word where they agree modulo two; the byte loop is
// the head, the tail and the odd pair.
static inline int Eq8(const uint8_t *a, const uint8_t *b, unsigned n)
{
	unsigned long d = (unsigned long) a ^ (unsigned long) b;

	if (n >= 8 && (d & 3ul) == 0) {
		const uint32_t *aw;
		const uint32_t *bw;

		while ((unsigned long) a & 3ul) {
			if (*a++ != *b++)
				return 0;
			--n;
		}
		aw = (const uint32_t *) (const void *) a;
		bw = (const uint32_t *) (const void *) b;
		// Two words a pass, each side's pair loaded together (work RAM
		// charges a change of row, and a and b usually lie in two).
		while (n >= 8) {
			uint32_t a0 = aw[0], a1 = aw[1];
			uint32_t b0 = bw[0], b1 = bw[1];

			if ((a0 ^ b0) | (a1 ^ b1))
				return 0;
			aw += 2;
			bw += 2;
			n -= 8;
		}
		while (n >= 4) {
			if (*aw++ != *bw++)
				return 0;
			n -= 4;
		}
		a = (const uint8_t *) (const void *) aw;
		b = (const uint8_t *) (const void *) bw;
	} else if (n >= 8 && (d & 1ul) == 0) {
		const uint16_t *ah;
		const uint16_t *bh;

		if ((unsigned long) a & 1ul) {
			if (*a++ != *b++)
				return 0;
			--n;
		}
		ah = (const uint16_t *) (const void *) a;
		bh = (const uint16_t *) (const void *) b;
		while (n >= 2) {
			if (*ah++ != *bh++)
				return 0;
			n -= 2;
		}
		a = (const uint8_t *) (const void *) ah;
		b = (const uint8_t *) (const void *) bh;
	}
	while (n--)
		if (*a++ != *b++)
			return 0;
	return 1;
}

static inline void Cpy8(uint8_t *d, const uint8_t *s, unsigned n)
{
	LP_CopyEq(d, s, n);
}

static inline uint16_t VWord(uint32_t a)
{
	a = (a * 2u) & 0xFFFFu;
	return (uint16_t) (um_ppu.vram[a] | (um_ppu.vram[a + 1u] << 8));
}

// Row ty of 4bpp tile t (VRAM bytes t*32) as eight nibbles. ty < 8 and
// the tile index is masked to VRAM here, so the bytes the row needs
// (o .. o + 17) cannot cross the end of VRAM and need no wrap of their
// own: t = 2047, ty = 7 puts the last of them at 0xFFFF.
static inline uint32_t Row4(unsigned t, unsigned ty)
{
	const uint8_t *v = um_ppu.vram;
	unsigned o = (t & 0x7FFu) * 32u + 2u * ty;

	return nib[v[o]] | (nib[v[o + 1u]] << 1) | (nib[v[o + 16u]] << 2) |
	       (nib[v[o + 17u]] << 3);
}

// Row ty of 2bpp tile t (VRAM bytes t*16); t = 4095, ty = 7 likewise
// ends at 0xFFFF.
static inline uint32_t Row2(unsigned t, unsigned ty)
{
	const uint8_t *v = um_ppu.vram;
	unsigned o = (t & 0xFFFu) * 16u + 2u * ty;

	return nib[v[o]] | (nib[v[o + 1u]] << 1);
}

// A packed row (pixel x in the nibble at bit 28 - 4x) as eight pixels.
// Always inlined: it is eight shifts and eight stores, and the call
// around them was a third of it again in the span loop.
static inline __attribute__((always_inline)) void Unpack(uint32_t r, uint8_t *px)
{
	px[0] = (uint8_t) (r >> 28);
	px[1] = (uint8_t) ((r >> 24) & 15);
	px[2] = (uint8_t) ((r >> 20) & 15);
	px[3] = (uint8_t) ((r >> 16) & 15);
	px[4] = (uint8_t) ((r >> 12) & 15);
	px[5] = (uint8_t) ((r >> 8) & 15);
	px[6] = (uint8_t) ((r >> 4) & 15);
	px[7] = (uint8_t) (r & 15);
}

// --- dirty VRAM pages ----------------------------------------------------------

static uint8_t dpage[256];
static unsigned ndpage;

LP_RAMFUNC static void GrabDirty(void)
{
	unsigned k;

	ndpage = 0;
	for (k = 0; k < 8; ++k) {
		uint32_t m = um_vram_dirty[k];
		unsigned b;

		um_vram_dirty[k] = 0;
		for (b = 0; m; ++b, m >>= 1)
			if (m & 1)
				dpage[ndpage++] = (uint8_t) (k * 32 + b);
	}
	um_vram_dirty_taken();
}

// --- palette ---------------------------------------------------------------------

static uint32_t pal_cg = 0xFFFFFFFFu;
static int pal_br = -1;
static uint32_t pal_gen;   // bumped at every rewrite (the spotlight's slots follow it)

static void Palette(unsigned br)
{
	const uint8_t *s = scale[br];
	unsigned i;

	if (um_ppu.cg_writes == pal_cg && (int) br == pal_br)
		return;
	pal_cg = um_ppu.cg_writes;
	pal_br = (int) br;
	++pal_gen;
	for (i = 0; i < 256; ++i) {
		unsigned c = um_ppu.cgram[2 * i] | (um_ppu.cgram[2 * i + 1] << 8);
		uint16_t rgb = (uint16_t) ((s[c & 31] << 10) | (s[(c >> 5) & 31] << 5) | s[(c >> 10) & 31]);

		LP_PalSet(i, rgb);
		if (i == 0)
			LP_BackdropA(rgb);
	}
}

// --- per-line values from HDMA ----------------------------------------------------
//
// The same evaluation as um_ppu_lines (ppu_render.c), for the registers the
// mapping uses: main screen and the BG1-3 scroll. A channel's write holds
// until its own next write; with the channels applied in order that gives
// the reference's result (a later channel overrides from its first write).

// Main screen by line (4-aligned: Lines() reads it a longword at a time),
// and BG1's scroll on line 0 (BG2/BG3's by line go into the slot, LSlot.cur).
static uint8_t ln_main[H] __attribute__((aligned(4)));
static uint16_t ln_h0, ln_v0;
static uint8_t ln_or;          // main-screen bits on any line
static uint8_t ln_and;         // ... on every line

#define EV_MAX 256
static struct {
	uint8_t ch, reg, mode;
	uint8_t line;
	uint8_t d[4];
} ev[EV_MAX];

#define HSIG_MAX 1024
static uint8_t hsig[HSIG_MAX];
static unsigned hsig_n;

// The per-line results of the last two HDMA settings (play alternates
// between two every frame, docs/video-design.md sec. 4), with what each
// bitmap layer decided for them, so a steady frame skips the line loops.
#define SIG_OFF 0xFFFFFFFFu
#define LSLOTS 2
typedef struct {
	uint8_t sig[HSIG_MAX];
	unsigned n;               // ~0: empty
	uint8_t or_, and_;
	uint16_t h0, v0;          // BG1 scroll on line 0
	uint32_t cur[2][H];       // BG2, BG3: per line (H << 16 | V), or SIG_OFF
	uint8_t on[2];
	// Per line, whether the game itself had the layer on, before the
	// steady-wave union in Lines(): bit y & 7 of byte y >> 3. The union
	// reads this and not cur[], or a frame would also inherit the wave row
	// of the previous frame of its own parity, which sits at different
	// lines as the water line moves.
	uint8_t rawon[2][(H + 7) / 8];
	uint32_t dgen[2];         // image generation the decision was made for
	uint8_t dkind[2];         // 0: nothing to draw; 1: the strip, dreg
	uint16_t dreg[2][4];      // BM3 scrollx, scrolly, screeny, height - 1
	// The steady-wave union holds only while the two settings alternate:
	// the Lines() call this slot was last used in, and whether its BG3
	// lines took the other slot's. Without the check a setting long gone
	// (the play before the ending) lit BG3's lines on a screen that has
	// BG3 off, and bitmap 2 showed what BG3's memory held: the credits'
	// glyphs and leftovers, seen on the console 2026-11-28.
	uint32_t seen;
	uint8_t unioned;
	// The union also holds only for the setting it took the lines from, and
	// only between settings of the same HUD mode: the setting a slot holds
	// (renumbered when a new one takes it, not when its decision is redone),
	// its HUD mode, and the other slot's setting its union used. Without
	// them a Start+R step kept the old place's lines lit for as long as the
	// cached decision stood, BG3's hidden rows among them (seen on the
	// console 2026-11-28 as a second of garbage).
	uint32_t setting, usetting;
	uint8_t hud;
	uint8_t playhead;         // the setting has play's HDMA head (PlayHead)
} LSlot;
static LSlot lslot[LSLOTS];
static LSlot *ls = lslot;
static uint32_t lines_now;    // Lines() calls so far
static uint32_t settings;     // settings the slots have taken so far

static void LinesForget(void)
{
	unsigned k;

	for (k = 0; k < LSLOTS; ++k) {
		lslot[k].n = ~0u;
		lslot[k].dgen[0] = lslot[k].dgen[1] = ~0u;
		lslot[k].seen = 0;
		lslot[k].unioned = 0;
		lslot[k].setting = 0;
		lslot[k].hud = 0;
		lslot[k].playhead = 0;
	}
}

// --- the HUD's place (Start+R, the owner's request of 2026-11-28) --------------
//
// lp_snesvid_hud_mode 0: as the SNES. Play's HDMA channel 6 shows BG3 on
// lines 64-79, 112-119 and 144-151 in every frame (the fixed head from
// 80:E5A3; docs/video-design.md sec. 4): lines 64-71 the lives, 72-79 the
// score and time, 144-151 the high score. Mode 1 moves them into the safe
// area at the screen's edges: score and time on lines 16-23, the lives
// under them on 24-31 (the owner's "lives below time"), the high score on
// 208-215 (the owner: a row lower than the first try's 200-207). Mode 2
// hides them. The wave row (lines 152 and below, from $0B8C) is left
// alone; where it reaches lines 208-215 the high score takes them. Lines
// 112-119 stay too: the pause's label is shown there. Only a frame with
// play's head is touched: the title, the menus and the ending draw BG3 for
// other things. A step changes the slots' settings, and the steady wave
// row's union takes nothing across it (LSlot). LP_SnesVideoHudCycle
// steps the mode (platform/lp_snespad.c); it lasts until power-off.
int lp_snesvid_hud_mode;

void LP_SnesVideoHudCycle(void)
{
	lp_snesvid_hud_mode = lp_snesvid_hud_mode >= 2 ? 0 : lp_snesvid_hud_mode + 1;
}

#define HUD_TOP 16u
#define HUD_BOTTOM 208u   // the owner: one row lower than the first try's 200

// cur: BG3's per-line H << 16 | V (an image line y shows plane line V + 1 + y).
// The place in force: the player's, except during a demo or a replay
// ($0204 bit 8, playback, docs/wram.md), which always show the SNES's (the
// owner, 2026-11-28: a place chosen in play had carried into the demos
// after a game over).
static inline unsigned HudMode(void)
{
	return (um_wram[0x0205] & 0x01) ? 0u : (unsigned) lp_snesvid_hud_mode;
}

// Whether this setting is play's: BG3 on lines 64-79, 112-119 and 144-151
// and off above 152 elsewhere (the HDMA head from 80:E5A3). The pause
// keeps it; the replay menu the pause can open does not.
__attribute__((noinline)) static int PlayHead(void)
{
	static const uint8_t on[6] = { 64, 79, 112, 119, 144, 151 };
	static const uint8_t off[6] = { 0, 63, 80, 111, 120, 143 };
	unsigned k;

	for (k = 0; k < 6; ++k)
		if (!(ln_main[on[k]] & 0x04) || (ln_main[off[k]] & 0x04))
			return 0;
	return 1;
}

// On a setting with play's head only.
__attribute__((noinline)) static void HudMove(uint32_t *cur, unsigned mode)
{
	// score and time, the lives, the high score: from, to
	static const uint8_t from[3] = { 72, 64, 144 };
	static const uint8_t to[3] = { HUD_TOP, HUD_TOP + 8u, HUD_BOTTOM };
	uint32_t src[3][8];
	unsigned k, i, y;

	for (k = 0; k < 3; ++k)
		for (i = 0; i < 8; ++i)
			src[k][i] = cur[from[k] + i];
	// The HUD's lines only: lines 112-119 (row 14) stay, the pause's
	// "PAUSE!" label is drawn there (BG3 map $05CD, 80:EA7B).
	for (y = 64; y < 80; ++y)
		ln_main[y] &= (uint8_t) ~0x04u;
	for (y = 144; y < 152; ++y)
		ln_main[y] &= (uint8_t) ~0x04u;
	if (mode != 1)
		return;
	for (k = 0; k < 3; ++k)
		for (i = 0; i < 8; ++i) {
			unsigned s = from[k] + i, t = to[k] + i;
			uint32_t v = src[k][i];

			cur[t] = (v & 0xFFFF0000u) | (((v & 0x3FFu) + s - t) & 0x3FFu);
			ln_main[t] |= 0x04;
		}
}

// One HDMA write held over lines y0..y1-1. BG2/BG3 scroll goes straight into
// the slot's per-line words (cur, H << 16 | V; the halves are set apart, as
// two arrays would be); BG1's only at line 0, the one line Lines() reads.
LP_RAMFUNC static void HdmaApply(unsigned e, unsigned y0, unsigned y1)
{
	unsigned reg = ev[e].reg, mode = ev[e].mode, y;
	const uint8_t *d = ev[e].d;

	// Tests, not a switch: GCC turned the switch into a bit test, 1 << (reg
	// - 14), a libgcc call on the SH-1.
	if (reg == 0x2C) {
		memset(&ln_main[y0], d[0], y1 - y0);
	} else if (reg >= 0x0D && reg <= 0x12) {
		unsigned bg = (reg - 0x0D) >> 1;
		int seth, setv;
		uint32_t hv, vv;

		if (reg & 1) {
			// $0D/$0F/$11: horizontal scroll (mode 3: then vertical).
			hv = (uint32_t) ((d[0] | (d[1] << 8)) & 0x3FF);
			vv = (uint32_t) ((d[2] | (d[3] << 8)) & 0x3FF);
			seth = mode == 2 || mode == 3;
			setv = mode == 3;
		} else {
			// $0E/$10/$12: vertical scroll.
			hv = 0;
			vv = (uint32_t) ((d[0] | (d[1] << 8)) & 0x3FF);
			seth = 0;
			setv = mode == 2;
		}
		if (bg == 0) {
			if (y0 == 0) {
				if (seth)
					ln_h0 = (uint16_t) hv;
				if (setv)
					ln_v0 = (uint16_t) vv;
			}
		} else {
			uint32_t *cur = ls->cur[bg - 1];

			if (seth && setv) {
				uint32_t w = hv << 16 | vv;

				// Four lines a pass, as Lines' own fill.
				for (y = y0; y + 4u <= y1; y += 4) {
					cur[y] = w;
					cur[y + 1] = w;
					cur[y + 2] = w;
					cur[y + 3] = w;
				}
				for (; y < y1; ++y)
					cur[y] = w;
			} else if (seth)
				for (y = y0; y < y1; ++y)
					cur[y] = (cur[y] & 0xFFFFu) | hv << 16;
			else if (setv)
				for (y = y0; y < y1; ++y)
					cur[y] = (cur[y] & 0xFFFF0000u) | vv;
		}
	}
}

// Returns 1 when the per-line values may have changed.
LP_RAMFUNC static int Lines(void)
{
	static const uint8_t len[8] = { 1, 2, 2, 4, 4, 4, 2, 4 };
	unsigned ch, n = 0, nev = 0, e, y, bg, en;
	unsigned hud = HudMode();
	int over = 0;

#define SIG(v) do { if (n < HSIG_MAX) hsig[n++] = (uint8_t) (v); else over = 1; } while (0)
	SIG(hud);
	SIG(um_ppu.reg[0x2C]);
	for (bg = 0; bg < 6; ++bg) {
		SIG(um_ppu.scroll[bg]);
		SIG(um_ppu.scroll[bg] >> 8);
	}
	SIG(um_io.hdmaen);
	// en: the enable bits shifted down a place a channel (a variable shift
	// is a libgcc call on the SH-1).
	for (ch = 0, en = um_io.hdmaen; ch < 8; ++ch, en >>= 1) {
		const uint8_t *c = um_io.dma[ch];
		// The table pointer as its bank and its offset: the offset is
		// what steps, so a byte costs one mask instead of two and an
		// or (the walk is a few hundred bytes a frame).
		uint32_t bank;
		unsigned off, nb;
		unsigned line = 0, mode, reg;

		if (!(en & 1u) || (c[0] & 0x40))
			continue;
		mode = c[0] & 7;
		nb = len[mode];
		reg = c[1];
		bank = (uint32_t) c[4] << 16;
		off = ((unsigned) c[3] << 8) | c[2];
		SIG(c[0]);
		SIG(reg);
		SIG(c[2]);
		SIG(c[3]);
		SIG(c[4]);
		while (line < H) {
			uint8_t count = um_rd8(bank | off);
			unsigned cnt, k, b;

			SIG(count);
			if (count == 0)
				break;
			off = (off + 1) & 0xFFFF;
			cnt = count & 0x7F;
			if (count & 0x80) {
				if (cnt == 0)
					cnt = 128;
				for (k = 0; k < cnt && line < H; ++k, ++line) {
					for (b = 0; b < nb; ++b) {
						uint8_t v = um_rd8(bank | off);

						SIG(v);
						if (nev < EV_MAX)
							ev[nev].d[b] = v;
						off = (off + 1) & 0xFFFF;
					}
					if (nev < EV_MAX) {
						ev[nev].ch = (uint8_t) ch;
						ev[nev].reg = (uint8_t) reg;
						ev[nev].mode = (uint8_t) mode;
						ev[nev].line = (uint8_t) line;
						++nev;
					} else {
						over = 1;
					}
				}
			} else {
				for (b = 0; b < nb; ++b) {
					uint8_t v = um_rd8(bank | off);

					SIG(v);
					if (nev < EV_MAX)
						ev[nev].d[b] = v;
					off = (off + 1) & 0xFFFF;
				}
				if (nev < EV_MAX) {
					ev[nev].ch = (uint8_t) ch;
					ev[nev].reg = (uint8_t) reg;
					ev[nev].mode = (uint8_t) mode;
					ev[nev].line = (uint8_t) line;
					++nev;
				} else {
					over = 1;
				}
				line += cnt;
			}
		}
	}
#undef SIG
	hsig_n = n;
	++lines_now;
	for (e = 0; e < LSLOTS; ++e)
		if (!over && lslot[e].n == n && Eq8(lslot[e].sig, hsig, n)) {
			ls = &lslot[e];
			// A decision that took BG3's lines from the other setting
			// stands only while that setting was the last frame's, and
			// is still the one in the other slot.
			if (ls->unioned && (lslot[e ^ 1u].seen + 1u != lines_now ||
			                    lslot[e ^ 1u].setting != ls->usetting))
				goto again;
			ls->seen = lines_now;
			ln_or = ls->or_;
			ln_and = ls->and_;
			return 0;
		}
	ls = (ls == &lslot[0]) ? &lslot[1] : &lslot[0];
	ls->setting = ++settings;
	ls->hud = (uint8_t) hud;
again:
	ls->seen = lines_now;
	Cpy8(ls->sig, hsig, n);
	ls->n = over ? ~0u : n;
	ls->dgen[0] = ls->dgen[1] = ~0u;

	memset(ln_main, um_ppu.reg[0x2C], sizeof ln_main);
	ln_h0 = um_ppu.scroll[0];
	ln_v0 = um_ppu.scroll[1];
	for (bg = 1; bg < 3; ++bg) {
		uint32_t base = (uint32_t) um_ppu.scroll[bg * 2] << 16 | um_ppu.scroll[bg * 2 + 1];
		uint32_t *cur = ls->cur[bg - 1];

		// Eight lines a pass (H is a multiple of 8): the loop's own
		// count and branch cost as much as a store.
		for (y = 0; y < H; y += 8) {
			cur[y] = base;
			cur[y + 1] = base;
			cur[y + 2] = base;
			cur[y + 3] = base;
			cur[y + 4] = base;
			cur[y + 5] = base;
			cur[y + 6] = base;
			cur[y + 7] = base;
		}
	}
	for (e = 0; e < nev; ++e) {
		unsigned end = (e + 1 < nev && ev[e + 1].ch == ev[e].ch) ? ev[e + 1].line : H;

		if (ev[e].line < end)
			HdmaApply(e, ev[e].line, end);
	}
	ls->playhead = (uint8_t) PlayHead();
	if (hud && ls->playhead)
		HudMove(ls->cur[1], hud);
	{
		// A longword of lines at a time, then its bytes folded.
		const uint32_t *w = (const uint32_t *) ln_main;
		uint32_t o = 0, a = 0xFFFFFFFFu;

		for (y = 0; y < H / 4; ++y) {
			o |= w[y];
			a &= w[y];
		}
		for (y = H / 4 * 4; y < H; ++y) {
			o |= ln_main[y];
			a &= 0xFFFFFF00u | ln_main[y];
		}
		o |= o >> 16;
		o |= o >> 8;
		a &= a >> 16;
		a &= a >> 8;
		ln_or = (uint8_t) o;
		ln_and = (uint8_t) a;
	}
	ls->or_ = ln_or;
	ls->and_ = ln_and;
	ls->h0 = ln_h0;
	ls->v0 = ln_v0;
	for (bg = 1; bg < 3; ++bg) {
		uint32_t *cur = ls->cur[bg - 1];
		// The other slot holds the other of the two settings play
		// alternates between (see LSlot). BG3's wave row is in only one
		// of them: with lp_snesvid_wave_steady the lines it shows are
		// drawn from this frame's scroll as well, so the row stops
		// strobing at 30 Hz (DIFFERENCES.md).
		const LSlot *alt = (ls == &lslot[0]) ? &lslot[1] : &lslot[0];
		const uint8_t *araw = alt->rawon[bg - 1];
		uint8_t *raw = ls->rawon[bg - 1];
		// (Play's two settings both show BG3, the HUD; a screen that has
		// BG3 off takes none of the other's lines either.)
		int steady = bg == 2 && lp_snesvid_wave_steady && alt->n != ~0u && alt->seen + 1u == lines_now &&
		             alt->hud == ls->hud && (ln_or & 0x04);
		uint8_t bit = (uint8_t) (bg == 1 ? 0x02 : 0x04), on = 0;

		// cur holds every line's scroll (HdmaApply); a line the layer is
		// not shown on becomes SIG_OFF. Eight lines a byte of raw, the
		// line's bit as a mask shifted up one place a line; first all
		// eight at once from two longwords of ln_main, for the usual
		// eight lines all shown or all hidden.
		uint32_t bits4 = bit * 0x01010101u;
		const uint32_t *w = (const uint32_t *) ln_main;

		for (y = 0; y < H; y += 8) {
			uint8_t rb = 0, ab;
			unsigned m, yy;

			if (y + 8 <= H) {
				uint32_t t0 = w[y >> 2] & bits4, t1 = w[(y >> 2) + 1] & bits4;

				if (t0 == bits4 && t1 == bits4) {
					raw[y >> 3] = 0xFF;
					on = 1;
					continue;
				}
				// The other slot's lines only now: a group all shown
				// never needs them.
				ab = steady ? araw[y >> 3] : 0;
				if (!(t0 | t1) && !ab) {
					cur[y] = SIG_OFF;
					cur[y + 1] = SIG_OFF;
					cur[y + 2] = SIG_OFF;
					cur[y + 3] = SIG_OFF;
					cur[y + 4] = SIG_OFF;
					cur[y + 5] = SIG_OFF;
					cur[y + 6] = SIG_OFF;
					cur[y + 7] = SIG_OFF;
					raw[y >> 3] = 0;
					continue;
				}
			} else {
				ab = steady ? araw[y >> 3] : 0;
			}
			for (m = 1, yy = y; m < 0x100u && yy < H; m <<= 1, ++yy) {
				if (ln_main[yy] & bit) {
					rb |= (uint8_t) m;
					on = 1;
				} else if (ab & m) {
					on = 1;
				} else {
					cur[yy] = SIG_OFF;
				}
			}
			raw[y >> 3] = rb;
		}
		ls->on[bg - 1] = on;
		if (bg == 2) {
			ls->unioned = (uint8_t) steady;
			ls->usetting = alt->setting;
		}
	}
	return 1;
}

// --- BG1: Loopy BG0 (priority 0, 8bpp chars) and BG1 (priority 1) -----------------

// (VRAM tile, palette) -> 0x8000 | 8bpp char (0 = an empty tile); 0 = not built.
static uint16_t k8[2048 * 8];
// VRAM tile -> 0x8000 | 4bpp cell (0 = empty); 0 = not built.
static uint16_t k4[2048];
// Per tile: bit p = k8[t*8+p] built, bit 8 = k4 built.
static uint16_t tuse[2048];
static unsigned next8, low4;
static uint8_t bg1_over;
static uint8_t hislot[4];            // SNES palette behind BG1 palslot s, 0xFF free
static uint16_t bg1_sw[2048];        // SNES map words as converted
static uint8_t bg1_sc, bg1_chr, bg1_ok, bg1_need_full;

static void Bg1Flush(void)
{
	memset(k8, 0, sizeof k8);
	memset(k4, 0, sizeof k4);
	memset(tuse, 0, sizeof tuse);
	next8 = 1;
	low4 = BG_CELLS_END;
	memset(hislot, 0xFF, sizeof hislot);
	LP_BgSubpal(1, 0, 0, 0, 0);
}

// Upload 8bpp char k from tile t in palette pal. Returns nonzero if any
// pixel is opaque.
LP_RAMFUNC static int Build8(unsigned t, unsigned pal, unsigned k)
{
	uint8_t buf[64];
	unsigned ty, x;
	uint32_t any = 0;
	uint8_t base = (uint8_t) (pal << 4);

	for (ty = 0; ty < 8; ++ty) {
		uint32_t r = Row4(t, ty);
		uint8_t *d = buf + ty * 8;
		uint8_t px[8];

		any |= r;
		// Unpack's constant shifts: `r >> (28 - 4 * x)` is a libgcc
		// call a pixel on the SH-1.
		Unpack(r, px);
		for (x = 0; x < 8; ++x) {
			uint8_t p = px[x];

			d[x] = p ? (uint8_t) (base | p) : 0;
		}
	}
	if (k)
		LP_TileQueue(k * 64u, buf, 64);
	return any != 0;
}

LP_RAMFUNC static int Build4(unsigned t, unsigned cell)
{
	uint8_t buf[32];
	unsigned ty;
	uint32_t any = 0;

	for (ty = 0; ty < 8; ++ty) {
		uint32_t r = Row4(t, ty);

		any |= r;
		buf[ty * 4] = (uint8_t) (r >> 24);
		buf[ty * 4 + 1] = (uint8_t) (r >> 16);
		buf[ty * 4 + 2] = (uint8_t) (r >> 8);
		buf[ty * 4 + 3] = (uint8_t) r;
	}
	if (cell)
		LP_TileQueue(cell * 32u, buf, 32);
	return any != 0;
}

static int TileEmpty4(unsigned t)
{
	unsigned ty;

	for (ty = 0; ty < 8; ++ty)
		if (Row4(t, ty))
			return 0;
	return 1;
}

static unsigned Char8(unsigned t, unsigned pal)
{
	uint16_t e = k8[t * 8 + pal];
	unsigned k;

	if (e)
		return e & 0x7FFF;
	if (TileEmpty4(t)) {
		k8[t * 8 + pal] = 0x8000;
		tuse[t] |= (uint16_t) (1u << pal);
		return 0;
	}
	if ((next8 + 1) * 2 > low4) {
		bg1_over = 1;
		return 0;
	}
	k = next8++;
	Build8(t, pal, k);
	k8[t * 8 + pal] = (uint16_t) (0x8000 | k);
	tuse[t] |= (uint16_t) (1u << pal);
	return k;
}

static unsigned Cell4(unsigned t)
{
	uint16_t e = k4[t];
	unsigned c;

	if (e)
		return e & 0x7FFF;
	if (TileEmpty4(t)) {
		k4[t] = 0x8000;
		tuse[t] |= 0x100;
		return 0;
	}
	if (low4 - 1 < next8 * 2) {
		bg1_over = 1;
		return 0;
	}
	c = --low4;
	Build4(t, c);
	k4[t] = (uint16_t) (0x8000 | c);
	tuse[t] |= 0x100;
	return c;
}

static int HiSlot(unsigned pal)
{
	unsigned s;

	for (s = 0; s < 4; ++s)
		if (hislot[s] == pal)
			return (int) s;
	for (s = 0; s < 4; ++s)
		if (hislot[s] == 0xFF) {
			hislot[s] = (uint8_t) pal;
			LP_BgSubpal(1, hislot[0] & 7, hislot[1] & 7, hislot[2] & 7, hislot[3] & 7);
			return (int) s;
		}
	return -1;
}

LP_RAMFUNC static void Bg1Cell(unsigned cx, unsigned cy, uint16_t w, int dup)
{
	unsigned t = ((w & 0x3FFu) + ((unsigned) bg1_chr << 8)) & 0x7FFu;
	unsigned pal = (w >> 10) & 7;
	uint16_t fl = (uint16_t) (w & 0xC000u);
	uint16_t c0 = 0, c1 = 0;

	if (w & 0x2000) {
		int s = HiSlot(pal);

		if (s >= 0) {
			unsigned c = Cell4(t);

			if (c)
				c1 = (uint16_t) (c | ((unsigned) s << 12) | LP_BG_CELL_SCREEN_B | fl);
			goto out;
		}
		++lp_sv_stats.bg1_hi_low;
	}
	{
		unsigned k = Char8(t, pal);

		if (k)
			c0 = (uint16_t) (k | fl);
	}
out:
	LP_Bg0Cell(cx, cy, c0);
	LP_Bg1Cell(cx, cy, c1);
	if (dup) {
		LP_Bg0Cell(cx + 32, cy, c0);
		LP_Bg1Cell(cx + 32, cy, c1);
	}
}

static void Bg1Convert(void)
{
	unsigned base = (unsigned) (bg1_sc >> 2) << 10;
	int wide = bg1_sc & 1;
	unsigned cy, cx;

	for (cy = 0; cy < 32; ++cy)
		for (cx = 0; cx < 32; ++cx) {
			unsigned rel = cy * 32 + cx;
			uint16_t w = VWord(base + rel);

			bg1_sw[rel] = w;
			Bg1Cell(cx, cy, w, !wide);
			if (wide) {
				w = VWord(base + 0x400 + rel);
				bg1_sw[0x400 + rel] = w;
				Bg1Cell(cx + 32, cy, w, 0);
			}
		}
}

LP_RAMFUNC static void Bg1Frame(int full)
{
	uint8_t sc = um_ppu.reg[0x07];
	uint8_t chr = (uint8_t) (um_ppu.reg[0x0B] & 0x0F);
	unsigned k;

	bg1_ok = 0;
	if (!(ln_or & 1)) {
		bg1_need_full = 1;
		return;
	}
	if ((sc & 2) || (um_ppu.reg[0x05] & 0x10)) {
		// 32x64 / 64x64 maps and 16x16 BG1 chars: not mapped.
		++lp_sv_stats.bg1_layout;
		bg1_need_full = 1;
		return;
	}
	if ((ln_and & 1) == 0)
		++lp_sv_stats.bg1_lines;
	bg1_ok = 1;
	if (full) {
		Bg1Flush();
		bg1_need_full = 1;
	}
	if (sc != bg1_sc || chr != bg1_chr)
		bg1_need_full = 1;
	bg1_sc = sc;
	bg1_chr = chr;
	if (!bg1_need_full) {
		unsigned base = (unsigned) (sc >> 2) << 10;
		unsigned span = (sc & 1) ? 0x800u : 0x400u;
		int wide = sc & 1;

		for (k = 0; k < ndpage; ++k) {
			unsigned p = dpage[k];
			unsigned a0 = p << 7, i;

			// Tile data under built chars: rebuild them in place.
			for (i = 0; i < 8; ++i) {
				unsigned t = p * 8 + i, pal, pu;
				uint16_t u = tuse[t];

				if (!u)
					continue;
				// pu: the palette bits shifted down a place a palette.
				for (pal = 0, pu = u; pal < 8; ++pal, pu >>= 1) {
					if (!(pu & 1u))
						continue;
					if ((k8[t * 8 + pal] & 0x7FFF) == 0) {
						if (!TileEmpty4(t))
							bg1_need_full = 1;   // was empty: its cells hold 0
					} else {
						Build8(t, pal, k8[t * 8 + pal] & 0x7FFF);
					}
				}
				if (u & 0x100) {
					if ((k4[t] & 0x7FFF) == 0) {
						if (!TileEmpty4(t))
							bg1_need_full = 1;
					} else {
						Build4(t, k4[t] & 0x7FFF);
					}
				}
			}
			// Map words.
			if (((a0 - base) & 0x7FFF) >= span && ((base - a0) & 0x7FFF) >= 128)
				continue;
			for (i = 0; i < 128; ++i) {
				unsigned rel = (a0 + i - base) & 0x7FFF;
				uint16_t w;

				if (rel >= span)
					continue;
				w = VWord(a0 + i);
				if (w == bg1_sw[rel])
					continue;
				bg1_sw[rel] = w;
				if (rel < 0x400)
					Bg1Cell(rel & 31, rel >> 5, w, !wide);
				else
					Bg1Cell(32 + (rel & 31), (rel - 0x400) >> 5, w, 0);
			}
		}
	}
	if (bg1_need_full || bg1_over) {
		if (bg1_over) {
			++lp_sv_stats.bg1_full;
			Bg1Flush();
			bg1_over = 0;
		}
		bg1_need_full = 0;
		Bg1Convert();
		if (bg1_over) {
			++lp_sv_stats.bg1_lost;
			bg1_over = 0;
		}
	}
	LP_Bg0Scroll(ls->h0, (uint16_t) (ls->v0 + 1));
	LP_Bg1Scroll(ls->h0, (uint16_t) (ls->v0 + 1));
	lp_sv_stats.chars8 = next8 - 1;
	lp_sv_stats.cells4 = BG_CELLS_END - low4;
}

// --- the spotlight: colour math on BG2 (82:DC3A) --------------------------------
//
// The screen after the credits and after a game over adds the sub screen,
// 68 sprites and nothing else, to BG2 (82:DC6F-DC88: $212D = $10, $2130 =
// $02, $2131 = $02, $2132 = $E0): a disc of light on the lattice, with the
// sketch and its label (BG3) unlit in front of it. The Loopy's blend would
// light BG3 too, so the light goes into bitmap 0 itself (decision V4): a
// BG2 pixel of colour i under a sprite pixel of colour j is drawn as
// palette entry 128 + k, slot k holding the sum of CGRAM i and j. Those
// entries are the SNES's sprite palettes, which nothing on the Loopy shows
// while no line's main screen has OBJ (ObjFrame then hides every sprite).
//
// The sprite pixels are worked out a line at a time as bitmap 0's lines
// are drawn (there is no room for a screen of them), and the lines are
// drawn again whenever the light comes, goes or moves. Only this case is
// drawn: BG2 alone takes the math, added, not halved, from the sub screen's
// OBJ alone, with a black fixed colour and no colour windows. Other colour
// math is counted (lp_sv_stats.math_other) and drawn without it; the
// reference renderer (ppu_render.c Math) is the general definition.

#define SPOT_SLOTS 128u

static uint8_t spot_on;                  // bitmap 0's lines are drawn lit
static uint8_t help_on;                  // bitmap 2's with the pause's controls ("the controls")
static unsigned spot_n;                  // slots in use
static uint16_t spot_key[SPOT_SLOTS];    // slot k: (i << 8) | j
static uint16_t spot_last = 0xFFFFu;     // the last key looked up ...
static unsigned spot_last_k;             // ... and its slot
static uint8_t spot_pal_new;             // slots added since the palette was set
static uint32_t spot_pages[8];           // VRAM pages (256 bytes) the sprites were read from

// The slot for BG2 colour i under sprite colour j, or -1 with all taken.
static int SpotSlot(unsigned i, unsigned j)
{
	uint16_t key = (uint16_t) ((i << 8) | j);
	unsigned k;

	if (key == spot_last)
		return (int) spot_last_k;
	for (k = 0; k < spot_n; ++k)
		if (spot_key[k] == key)
			break;
	if (k == spot_n) {
		if (spot_n == SPOT_SLOTS)
			return -1;
		spot_key[spot_n++] = key;
		spot_pal_new = 1;
	}
	spot_last = key;
	spot_last_k = k;
	return (int) k;
}

// The sub screen on line y: sprite colour indices (0 none), in the
// reference's order (ppu_render.c DrawOBJ and Top): higher priority bits
// first, then the first sprite in rotation order. Tiles and sizes as
// ObjFrame addresses them.
static void SpotSub(unsigned y, uint8_t *sub)
{
	static const uint8_t sizes[8][2] = {
		{ 8, 16 }, { 8, 32 }, { 8, 64 }, { 16, 32 }, { 16, 64 }, { 32, 64 }, { 16, 32 }, { 16, 32 },
	};
	uint8_t pri[W];
	uint8_t obsel = um_ppu.reg[0x01];
	unsigned base = (unsigned) (obsel & 7) << 13;
	unsigned ofs2 = ((unsigned) ((obsel >> 3) & 3) + 1) << 13;
	const uint8_t *osz = sizes[(obsel >> 5) & 7];
	unsigned first = (um_ppu_obj_rotation && (um_ppu.reg[0x03] & 0x80)) ?
	                 ((unsigned) (um_ppu.oam_reload >> 1) & 0x7F) : 0;
	unsigned k;

	memset(sub, 0, W);
	memset(pri, 0, W);
	for (k = 0; k < 128; ++k) {
		unsigned i = (first + k) & 127;
		const uint8_t *e = um_ppu.oam + i * 4;
		unsigned hib = (um_ppu.oam[0x200 + i / 4] >> ((i & 3) * 2)) & 3;
		int sx = e[0] | (int) ((hib & 1) << 8);
		unsigned attr = e[3], tile = e[2] | ((attr & 1) << 8);
		unsigned n = osz[hib >> 1], ky = (y - e[1]) & 0xFFu, ty, c;
		uint8_t pr = (uint8_t) (((attr >> 4) & 3) + 1);
		uint8_t cb = (uint8_t) (0x80 + ((attr >> 1) & 7) * 16);

		if (ky >= n)
			continue;
		if (sx >= 256)
			sx -= 512;
		ty = (attr & 0x80) ? n - 1 - ky : ky;
		for (c = 0; c < n; c += 8) {
			// Column c of the sprite's pixels comes from tile column
			// tc of the character, flipped as a whole.
			unsigned tc = (attr & 0x40) ? n - 8 - c : c;
			unsigned tt = tile + (tc >> 3) + 16 * (ty >> 3);
			unsigned t = ((base + ((tt & 0x100) ? ofs2 : 0) + (tt & 0xFF) * 32u) >> 5) & 0x7FF;
			uint8_t px[8];
			unsigned q;

			spot_pages[t >> 8] |= 1u << ((t >> 3) & 31);
			Unpack(Row4(t, ty & 7), px);
			for (q = 0; q < 8; ++q) {
				int xx = sx + (int) (c + q);
				unsigned p = px[(attr & 0x40) ? 7 - q : q];

				if (!p || xx < 0 || xx >= (int) W)
					continue;
				if (pri[xx] >= pr)
					continue;
				sub[xx] = (uint8_t) (cb + p);
				pri[xx] = pr;
			}
		}
	}
}

// Light pixels x0..x1-1 of bitmap 0's line y (BG2 colour indices). Kept
// out of line, like the rest of the spotlight: the callers live in work
// RAM, and inlined there this would take RAM the game needs.
__attribute__((noinline)) static void SpotLine(unsigned y, uint8_t *line, unsigned x0, unsigned x1)
{
	uint8_t sub[W];
	unsigned x;

	SpotSub(y, sub);
	for (x = x0; x < x1; ++x) {
		unsigned i = line[x], j = sub[x];
		int k;

		if (!i || !j)
			continue;
		k = SpotSlot(i, j);
		if (k < 0)
			++lp_sv_stats.spot_full;
		else
			line[x] = (uint8_t) (128u + (unsigned) k);
	}
}

static void HelpLine(unsigned y, uint8_t *line, unsigned x0, unsigned x1);

// What the images carry besides their BG: bitmap 0 (BG2) the spotlight,
// bitmap 2 (BG3) the pause screen's controls. Out of line, as SpotLine.
__attribute__((noinline)) static void BmpExtra(unsigned bg, unsigned y, uint8_t *line, unsigned x0, unsigned x1)
{
	if (bg == 1)
		SpotLine(y, line, x0, x1);
	else
		HelpLine(y, line, x0, x1);
}

// --- BG2 / BG3: screen images in bitmap VRAM --------------------------------------
//
// Image line y holds the BG as seen on screen line y for the (H, V) scroll
// in sig[y]; a line whose scroll or visibility changes is drawn again, and
// cells whose map word or tile data changed are drawn again where lines
// show them. BG3's image has a helper for the wave row, which moves every
// frame: when the lines that changed are one band of one scroll, it is
// shown by bitmap 3 from a 32-row strip of the BG plane, with only register
// changes while it moves.

#define SIG_BAD 0xFFFFFFFEu
#define PG_SLOTS 16
#define CELLS_MAX 64
#define STRIP_ROWS 32u
#define STRIP_VRAM (0x10000u + 224u * 256u)

typedef struct {
	uint8_t bg;             // 1 = BG2, 2 = BG3
	uint8_t strip_ok;       // may use bitmap 3
	uint32_t row0;          // bitmap VRAM offset of image line 0
	uint8_t on;
	// the configuration the image is drawn with
	uint8_t sc, nba, big, cfg_ok;
	unsigned base, wsh, mapw, maph, tsh, pwm, phm, chr, tmask;
	uint8_t bpp2;
	uint32_t sig[H];
	uint8_t mapsh[8192];    // the map's VRAM bytes as drawn
	uint8_t used[512];      // tiles referenced (bit per tile index)
	uint32_t usedpg[8];     // VRAM pages holding them
	uint8_t pgslot[256];
	uint8_t pgdata[PG_SLOTS][256];
	unsigned npg;
	uint8_t strip_valid, strip_on;
	unsigned s0;
	uint16_t cells[CELLS_MAX];
	unsigned ncells;
	uint8_t cells_over;
	uint32_t gen;           // bumped whenever sig[] or the strip changes
	uint32_t rmask[2];      // map rows some image line or the strip shows
	uint32_t rmask_gen;     // gen + 1 it was computed for (0: never)
} Bmp;

static Bmp bmp2, bmp3;

// 1 << n as table loads: a variable shift is a libgcc call on the SH-1.
static const uint8_t bit8[8] = { 1, 2, 4, 8, 16, 32, 64, 128 };
static const uint32_t bit32[32] = {
	1u << 0, 1u << 1, 1u << 2, 1u << 3, 1u << 4, 1u << 5, 1u << 6, 1u << 7,
	1u << 8, 1u << 9, 1u << 10, 1u << 11, 1u << 12, 1u << 13, 1u << 14, 1u << 15,
	1u << 16, 1u << 17, 1u << 18, 1u << 19, 1u << 20, 1u << 21, 1u << 22, 1u << 23,
	1u << 24, 1u << 25, 1u << 26, 1u << 27, 1u << 28, 1u << 29, 1u << 30, 1u << 31,
};

// Shifts by a layer's tile-size (tsh) and map-width (wsh) exponents as
// constant shifts: BmpConfig gives tsh 3 or 4 and wsh 5 or 6 and nothing
// else, so a third arm would be dead code -- and a shift by a variable
// amount is a libgcc call on the SH-1, which is what the dead arm cost.
// ...also as plain values, so a loop can hold the exponent in a local
// instead of reloading it from the layer through a pointer the pixel
// stores may alias.
#define SHR_TV(s, x) ((s) == 4 ? (x) >> 4 : (x) >> 3)
#define SHL_TV(s, x) ((s) == 4 ? (x) << 4 : (x) << 3)
#define SHR_WV(s, x) ((s) == 6 ? (x) >> 6 : (x) >> 5)
#define SHL_WV(s, x) ((s) == 6 ? (x) << 6 : (x) << 5)
#define SHR_T(b, x) SHR_TV((b)->tsh, (x))
#define SHL_T(b, x) SHL_TV((b)->tsh, (x))
#define SHR_W(b, x) SHR_WV((b)->wsh, (x))
#define SHL_W(b, x) SHL_WV((b)->wsh, (x))

// Pixels x0..x1-1 of plane line py at horizontal scroll h (screen x + h =
// plane x) into out[x0..x1-1]: SNES colour index, 0 transparent.
// Everything the loop needs from the layer is taken once: the pixel
// stores may alias the layer (both are bytes), so a field read inside
// the loop is loaded again after every store.
//
// The tile page a used tile belongs to is the tile index shifted, not a
// product masked to VRAM: a 4bpp tile is 32 bytes, so tile t of 2047
// ends at byte 0xFFFF and page = t >> 3 -- the same value as the index
// into used[].
LP_RAMFUNC static void Span(Bmp *b, unsigned py, unsigned h, uint8_t *out, unsigned x0, unsigned x1)
{
	const uint8_t *v = um_ppu.vram;
	unsigned tsh = b->tsh, tsz = SHL_TV(tsh, 1u), tm = tsz - 1;
	unsigned big = tm == 15;
	unsigned rowbase = b->base + SHL_W(b, SHR_TV(tsh, py));
	unsigned ty = py & tm;
	unsigned pwm = b->pwm, tmask = b->tmask, chr = b->chr, bpp2 = b->bpp2;
	uint8_t *used = b->used;
	uint32_t *usedpg = b->usedpg;
	unsigned x = x0;

	lp_sv_stats.bm_px[b->bg] += x1 - x0;
	while (x < x1) {
		unsigned mx = (h + x) & pwm;
		unsigned tx = mx & tm;
		unsigned run = tsz - tx;
		unsigned a = ((rowbase + (big ? mx >> 4 : mx >> 3)) * 2u) & 0xFFFFu;
		unsigned w = Le16At(v + a);
		unsigned sy = (w & 0x8000) ? tm - ty : ty;
		unsigned t = (w & 0x3FF) + ((sy >> 3) << 4) + chr;
		unsigned cb, k, t0, u0, pg;
		uint8_t *o = out + x;
		uint32_t r0, r1 = 0;

		if (run > x1 - x)
			run = x1 - x;
		t0 = t & tmask;
		u0 = t0 >> 3;
		if (bpp2) {
			cb = ((w >> 10) & 7) << 2;
			r0 = Row2(t0, sy & 7);
			pg = t0 >> 4;
		} else {
			cb = ((w >> 10) & 7) << 4;
			r0 = Row4(t0, sy & 7);
			pg = u0;
		}
		// A tile marked already has its page marked: the two are set
		// only here and cleared together (BmpReset), so the stores,
		// dear in work RAM, are made once a tile.
		if (!(used[u0] & bit8[t0 & 7])) {
			used[u0] |= bit8[t0 & 7];
			usedpg[pg >> 5] |= bit32[pg & 31];
		}
		if (big) {
			unsigned t1 = (t + 1) & tmask, u1 = t1 >> 3;

			r1 = bpp2 ? Row2(t1, sy & 7) : Row4(t1, sy & 7);
			if (!(used[u1] & bit8[t1 & 7])) {
				used[u1] |= bit8[t1 & 7];
				pg = bpp2 ? t1 >> 4 : u1;
				usedpg[pg >> 5] |= bit32[pg & 31];
			}
		}
		if (!(r0 | r1)) {
			k = 0;
			if (((unsigned long) o & 3ul) == 0) {
				uint32_t *ow = (uint32_t *) (void *) o;

				while (k + 4 <= run) {
					*ow++ = 0;
					k += 4;
				}
			}
			for (; k < run; ++k)
				o[k] = 0;
		} else {
			uint8_t px[16];
			const uint8_t *p;

			// A run never leaves the tile, so the pixel's index
			// into px[] is the plane x itself.
			Unpack(r0, px);
			if (big)
				Unpack(r1, px + 8);
			if (w & 0x4000) {
				p = px + (tm - tx);
				for (k = 0; k < run; ++k) {
					unsigned c = *p--;

					// c ? cb + c : 0 without a branch: c < 16,
					// so (c + 15) >> 4 is 1 just when c is not 0.
					o[k] = (uint8_t) ((cb + c) & (0u - ((c + 15u) >> 4)));
				}
			} else {
				p = px + tx;
				for (k = 0; k < run; ++k) {
					unsigned c = p[k];

					o[k] = (uint8_t) ((cb + c) & (0u - ((c + 15u) >> 4)));
				}
			}
		}
		x += run;
	}
}

LP_RAMFUNC static void BmpLine(Bmp *b, unsigned y, uint32_t sig)
{
	uint8_t line[W] __attribute__((aligned(4)));

	unsigned ex = b->bg == 1 ? spot_on : help_on;

	++lp_sv_stats.bm_lines[b->bg];
	if (sig == SIG_OFF && !ex) {
		LP_BitmapFill(b->row0 + y * W, 0, W);
	} else {
		if (sig == SIG_OFF) {
			memset(line, 0, sizeof line);
		} else {
			unsigned py = ((sig & 0x3FF) + 1 + y) & b->phm;

			Span(b, py, sig >> 16, line, 0, W);
		}
		if (ex)
			BmpExtra(b->bg, y, line, 0, W);
		LP_BitmapPut(b->row0 + y * W, line, W);
	}
	b->sig[y] = sig;
	++b->gen;
}

static void StripRender(Bmp *b)
{
	uint8_t line[W] __attribute__((aligned(4)));
	unsigned d;

	++lp_sv_stats.strip_draws;
	for (d = 0; d < STRIP_ROWS; ++d) {
		Span(b, (b->s0 + d) & b->phm, 0, line, 0, W);
		LP_BitmapPut(STRIP_VRAM + d * W, line, W);
	}
	b->strip_valid = 1;
	++b->gen;
}

static int BmpConfig(Bmp *b)
{
	unsigned bg = b->bg;
	uint8_t sc = um_ppu.reg[0x07 + bg];
	uint8_t nba = (uint8_t) (bg < 2 ? (um_ppu.reg[0x0B] >> (4 * bg)) & 15 : (um_ppu.reg[0x0C] >> (4 * (bg - 2))) & 15);
	uint8_t big = (uint8_t) ((um_ppu.reg[0x05] >> (4 + bg)) & 1);

	if (b->cfg_ok && sc == b->sc && nba == b->nba && big == b->big)
		return 0;
	b->cfg_ok = 1;
	b->sc = sc;
	b->nba = nba;
	b->big = big;
	b->base = (unsigned) (sc >> 2) << 10;
	b->wsh = (sc & 1) ? 6 : 5;
	b->mapw = (sc & 1) ? 64 : 32;
	b->maph = (sc & 2) ? 64 : 32;
	b->tsh = big ? 4 : 3;
	b->pwm = (b->mapw << b->tsh) - 1;
	b->phm = (b->maph << b->tsh) - 1;
	b->bpp2 = bg == 2;
	b->chr = b->bpp2 ? (unsigned) nba << 9 : (unsigned) nba << 8;
	b->tmask = b->bpp2 ? 4095 : 2047;
	return 1;
}

static void BmpReset(Bmp *b)
{
	unsigned y, n = b->mapw * b->maph, i;

	for (y = 0; y < H; ++y)
		b->sig[y] = SIG_BAD;
	memset(b->used, 0, sizeof b->used);
	memset(b->usedpg, 0, sizeof b->usedpg);
	memset(b->pgslot, 0, sizeof b->pgslot);
	b->npg = 0;
	b->strip_valid = 0;
	for (i = 0; i < 2 * n; ++i)
		b->mapsh[i] = um_ppu.vram[(2 * b->base + i) & 0xFFFF];
	++lp_sv_stats.bm_full;
	++b->gen;
}

// The map rows some image line or the strip shows (rmask), worked out
// again only when the lines or the strip changed (gen).
LP_RAMFUNC static void RowMask(Bmp *b)
{
	unsigned y, d;

	if (b->rmask_gen == b->gen + 1)
		return;
	b->rmask[0] = b->rmask[1] = 0;
	for (y = 0; y < H; ++y) {
		uint32_t s = b->sig[y];
		unsigned r;

		if (s >= SIG_BAD)
			continue;
		r = SHR_T(b, ((s & 0x3FF) + 1 + y) & b->phm) & 63;
		b->rmask[r >> 5] |= bit32[r & 31];
	}
	if (b->strip_valid)
		for (d = 0; d < STRIP_ROWS; ++d) {
			unsigned r = SHR_T(b, (b->s0 + d) & b->phm) & 63;

			b->rmask[r >> 5] |= bit32[r & 31];
		}
	b->rmask_gen = b->gen + 1;
}

LP_RAMFUNC static void AddCell(Bmp *b, unsigned rel)
{
	unsigned row = SHR_W(b, rel);

	// A cell in a row nothing shows needs no drawing: a line that starts
	// showing it later is drawn whole. (BG3's map area is also OBJ
	// character VRAM, rewritten during play in rows HDMA never shows.)
	RowMask(b);
	if (!(b->rmask[(row >> 5) & 1] & bit32[row & 31]))
		return;
	if (b->ncells == CELLS_MAX) {
		b->cells_over = 1;
		return;
	}
	b->cells[b->ncells++] = (uint16_t) rel;
}

// Cells whose map word or tile data changed (the pages in dpage[]).
LP_RAMFUNC static void BmpDirty(Bmp *b)
{
	unsigned k, nwords = b->mapw * b->maph;
	uint8_t chg[512];
	int any_tile = 0;

	b->ncells = 0;
	b->cells_over = 0;
	for (k = 0; k < ndpage; ++k) {
		unsigned p = dpage[k], a0 = p << 7, i;

		if (((a0 - b->base) & 0x7FFF) < nwords || ((b->base - a0) & 0x7FFF) < 128) {
			const uint8_t *vp = um_ppu.vram + p * 256u;

			VPROF(10);
			i = 0;
			while (i < 128) {
				unsigned rel = (a0 + i - b->base) & 0x7FFF, run, j;

				if (rel >= nwords) {
					++i;
					continue;
				}
				run = nwords - rel;
				if (run > 128 - i)
					run = 128 - i;
				if (!Eq8(b->mapsh + 2 * rel, vp + 2 * i, 2 * run)) {
					uint8_t *s = b->mapsh + 2 * rel;
					const uint8_t *v = vp + 2 * i;

					// A map word as one halfword (both sides even).
					for (j = 0; j < run; ++j, s += 2, v += 2)
						if (*(const um_sv_u16a *) (const void *) s != *(const um_sv_u16a *) (const void *) v) {
							DBG("f%lu bg%u map rel %03X %02X%02X->%02X%02X\n", um_frame, b->bg, rel + j, s[1],
							    s[0], v[1], v[0]);
							s[0] = v[0];
							s[1] = v[1];
							AddCell(b, rel + j);
						}
				}
				i += run;
			}
			VPROF(2);
		}
		if (b->usedpg[p >> 5] & bit32[p & 31]) {
			unsigned tpp = b->bpp2 ? 16 : 8, tsz = b->bpp2 ? 16 : 32;

			VPROF(11);
			unsigned t0 = b->bpp2 ? p * 16 : p * 8;
			const uint8_t *vp = um_ppu.vram + p * 256;
			unsigned slot = b->pgslot[p];

			for (i = 0; i < tpp; ++i) {
				unsigned t = t0 + i;

				if (!(b->used[t >> 3] & bit8[t & 7]))
					continue;
				if (slot && Eq8(b->pgdata[slot - 1] + i * tsz, vp + i * tsz, tsz))
					continue;
				DBG("f%lu bg%u tile %03X page %02X slot %u\n", um_frame, b->bg, t, p, slot);
				if (!any_tile) {
					memset(chg, 0, sizeof chg);
					any_tile = 1;
				}
				chg[t >> 3] |= bit8[t & 7];
			}
			if (!slot && b->npg < PG_SLOTS)
				slot = b->pgslot[p] = (uint8_t) ++b->npg;
			if (slot)
				Cpy8(b->pgdata[slot - 1], vp, 256);
			VPROF(2);
		}
	}
	if (any_tile) {
		// The map's rows that something shows (AddCell drops a cell in
		// any other), so everything it needs is a local and the 8px case
		// (one tile a cell) has the inner loop out of it.
		const uint8_t *m = b->mapsh;
		unsigned chr = b->chr, tmask = b->tmask, mapw = b->mapw, maph = b->maph, r, c;

		RowMask(b);
		for (r = 0, k = 0; r < maph; ++r, k += mapw, m += 2 * mapw) {
			const uint8_t *mm = m;

			if (!(b->rmask[(r >> 5) & 1] & bit32[r & 31]))
				continue;
			if (b->tsh == 3) {
				for (c = 0; c < mapw; ++c, mm += 2) {
					unsigned t = ((mm[0] | ((mm[1] & 3) << 8)) + chr) & tmask;

					if (chg[t >> 3] & bit8[t & 7])
						AddCell(b, k + c);
				}
			} else {
				static const uint8_t add[4] = { 0, 1, 16, 17 };

				for (c = 0; c < mapw; ++c, mm += 2) {
					unsigned t = (mm[0] | ((mm[1] & 3) << 8)) + chr, j;

					for (j = 0; j < 4; ++j) {
						unsigned tt = (t + add[j]) & tmask;

						if (chg[tt >> 3] & bit8[tt & 7]) {
							AddCell(b, k + c);
							break;
						}
					}
				}
			}
		}
	}
}

// Draw the listed cells again wherever the image or the strip shows them.
LP_RAMFUNC static void BmpCells(Bmp *b)
{
	uint8_t line[W + 16] __attribute__((aligned(4)));
	unsigned tsz = SHL_T(b, 1u), pw = b->pwm + 1;
	unsigned y, i;

	if (b->cells_over) {
		DBG("f%lu bg%u cells over\n", um_frame, b->bg);
		for (y = 0; y < H; ++y)
			b->sig[y] = SIG_BAD;
		b->strip_valid = 0;
		++lp_sv_stats.bm_full;
		++b->gen;
		return;
	}
	if (!b->ncells)
		return;
	lp_sv_stats.bm_cells[b->bg] += b->ncells;
	{
		uint32_t rows[2] = { 0, 0 };
		// Each cell's map row and plane x, worked out once instead of
		// once per line that shows the row.
		uint8_t crow[CELLS_MAX];
		uint16_t cx0[CELLS_MAX];
		unsigned ncells = b->ncells, mapm = b->mapw - 1, pwm = b->pwm;

		for (i = 0; i < ncells; ++i) {
			unsigned rel = b->cells[i];
			unsigned r = SHR_W(b, rel) & 63;

			crow[i] = (uint8_t) r;
			cx0[i] = (uint16_t) SHL_T(b, rel & mapm);
			rows[r >> 5] |= bit32[r & 31];
		}
		// Each line: one span over its changed cells (the wave row's
		// tiles animate, and all 32 cells of it change at once).
		for (y = 0; y < H; ++y) {
			uint32_t s = b->sig[y];
			unsigned py, row, h, lo = W, hi = 0;

			if (s >= SIG_BAD)
				continue;
			py = ((s & 0x3FF) + 1 + y) & b->phm;
			row = SHR_T(b, py) & 63;
			if (!(rows[row >> 5] & bit32[row & 31]))
				continue;
			h = s >> 16;
			for (i = 0; i < ncells; ++i) {
				unsigned xs, x1;

				if (crow[i] != row)
					continue;
				xs = (cx0[i] - h) & pwm;
				if (xs < W) {
					x1 = xs + tsz > W ? W : xs + tsz;
					if (xs < lo)
						lo = xs;
					if (x1 > hi)
						hi = x1;
				}
				if (xs + tsz > pw) {
					x1 = xs + tsz - pw;
					if (x1 > W)
						x1 = W;
					lo = 0;
					if (x1 > hi)
						hi = x1;
				}
			}
			if (lo < hi) {
				Span(b, py, h, line, lo, hi);
				if (b->bg == 1 ? spot_on : help_on)
					BmpExtra(b->bg, y, line, lo, hi);
				LP_BitmapPut(b->row0 + y * W + lo, line + lo, hi - lo);
			}
		}
		if (b->strip_valid) {
			unsigned d;

			for (d = 0; d < STRIP_ROWS; ++d) {
				unsigned pr = (b->s0 + d) & b->phm, row = SHR_T(b, pr) & 63, lo = W, hi = 0;

				if (!(rows[row >> 5] & bit32[row & 31]))
					continue;
				for (i = 0; i < ncells; ++i) {
					unsigned x0 = cx0[i], x1;

					if (crow[i] != row)
						continue;
					if (x0 >= W)
						continue;
					x1 = x0 + tsz > W ? W : x0 + tsz;
					if (x0 < lo)
						lo = x0;
					if (x1 > hi)
						hi = x1;
				}
				if (lo < hi) {
					Span(b, pr, 0, line, lo, hi);
					LP_BitmapPut(STRIP_VRAM + d * W + lo, line + lo, hi - lo);
				}
			}
		}
	}
}

LP_RAMFUNC static void BmpFrame(Bmp *b, int full)
{
	unsigned li = b->bg - 1u;
	const uint32_t *cur = ls->cur[li];
	unsigned y, y0 = H, y1 = 0, n;
	int single;

	b->on = ls->on[li];
	b->strip_on = 0;
	if (!b->on) {
		// Nothing shown: forget the image, it is drawn again when needed.
		if (b->cfg_ok) {
			b->cfg_ok = 0;
			for (y = 0; y < H; ++y)
				b->sig[y] = SIG_BAD;
			++b->gen;
		}
		return;
	}
	if (BmpConfig(b) || full) {
		BmpReset(b);
	} else {
		VPROF(2);
		BmpDirty(b);
		VPROF(7);
		BmpCells(b);
		VPROF(b->bg == 1 ? 4 : 5);
	}
	if (ls->dgen[li] == b->gen) {
		// Same lines, same image as when this setting was last seen.
		if (ls->dkind[li] == 1) {
			LP_BmLayer(3, ls->dreg[li][0], ls->dreg[li][1], 0, ls->dreg[li][2], W - 1, ls->dreg[li][3]);
			b->strip_on = 1;
		}
		return;
	}
	// A line as drawn (the same setting, or hidden then and now) first:
	// most lines, one compare. Two lines a pass, each array's pair loaded
	// together: work RAM charges a change of row, and cur and sig lie in
	// different rows (H is even).
	for (y = 0; y < H; y += 2) {
		uint32_t c0 = cur[y], c1 = cur[y + 1];
		uint32_t s0 = b->sig[y], s1 = b->sig[y + 1];
		unsigned yy;

		if (!((c0 ^ s0) | (c1 ^ s1)))
			continue;
		for (yy = y; yy < y + 2; ++yy) {
			uint32_t c = cur[yy];

			if (c == b->sig[yy])
				continue;
			if (c == SIG_OFF) {
				BmpLine(b, yy, SIG_OFF);
			} else {
				if (yy < y0)
					y0 = yy;
				y1 = yy + 1;
			}
		}
	}
	if (y0 >= y1) {
		ls->dgen[li] = b->gen;
		ls->dkind[li] = 0;
		return;
	}
	n = y1 - y0;
	DBG("f%lu bg%u cand lines %u-%u (sig %08X)\n", um_frame, b->bg, y0, y1 - 1, (unsigned) cur[y0]);
	single = b->strip_ok && b->pwm == 255 && n <= STRIP_ROWS;
	for (y = y0; y < y1 && single; ++y)
		if (cur[y] != cur[y0])
			single = 0;
	if (single) {
		unsigned pr0 = ((cur[y0] & 0x3FF) + 1 + y0) & b->phm;
		unsigned d0 = (pr0 - b->s0) & b->phm;

		if (!b->strip_valid || d0 + n > STRIP_ROWS) {
			b->s0 = (n + 7 <= STRIP_ROWS) ? pr0 & ~7u : pr0;
			StripRender(b);
			d0 = (pr0 - b->s0) & b->phm;
		}
		for (y = y0; y < y1; ++y)
			if (b->sig[y] != SIG_OFF)
				BmpLine(b, y, SIG_OFF);
		ls->dreg[li][0] = (uint16_t) ((cur[y0] >> 16) & 255);
		ls->dreg[li][1] = (uint16_t) (0x100 | ((224 + d0) & 255));
		ls->dreg[li][2] = (uint16_t) y0;
		ls->dreg[li][3] = (uint16_t) (n - 1);
		LP_BmLayer(3, ls->dreg[li][0], ls->dreg[li][1], 0, ls->dreg[li][2], W - 1, ls->dreg[li][3]);
		b->strip_on = 1;
		ls->dgen[li] = b->gen;
		ls->dkind[li] = 1;
		return;
	}
	for (y = y0; y < y1; ++y)
		if (cur[y] != SIG_OFF && cur[y] != b->sig[y])
			BmpLine(b, y, cur[y]);
	ls->dgen[li] = b->gen;
	ls->dkind[li] = 0;
}

// --- OBJ ---------------------------------------------------------------------------
//
// A cache of SNES OBJ tiles in the 256-cell window: 64 quads (2x2 cells on
// the Loopy's 8-cell row stride), each holding one 16x16 sprite's four
// cells or up to four 8x8 tiles.

#define NQUAD 64
static uint8_t q_type[NQUAD];       // 0 free, 1 16x16, 2 8x8 group
static uint8_t q_sub[NQUAD];        // group: bit j = sub-cell j used
static uint16_t q_key[NQUAD][4];
static uint16_t q_frame[NQUAD];
static uint16_t o8[2048], o16[2048]; // tile -> 0x8000 | quad*4 + sub (o16: sub 0)
static uint16_t obj_frame;
static uint32_t oam_prev[128];      // what was last staged per OAM id
// Slots 0..oam_n-1 are the ones this frame staged; every slot above
// holds LP_OAM_HIDDEN already, so a frame gives back only the slots it
// used to use. obj_all_hidden: all 128 are hidden and ObjHideAll has
// nothing to do (the picture goes to a blank or a non-mapped mode for
// runs of frames).
static unsigned oam_n;
static uint8_t obj_all_hidden;

static void ObjHideAll(void)
{
	unsigned i;

	if (obj_all_hidden)
		return;
	for (i = 0; i < 128; ++i)
		oam_prev[i] = LP_OAM_HIDDEN;
	LP_OamHideAll();
	oam_n = 0;
	obj_all_hidden = 1;
}

static unsigned QuadCell(unsigned q, unsigned j)
{
	return (q >> 2) * 16 + (q & 3) * 2 + (j & 1) + (j >> 1) * 8;
}

// The SNES tile bytes each window cell was last built from. Char VRAM
// starts cleared, which is what an all-zero tile converts to.
static uint8_t ocell_src[256][32];

LP_RAMFUNC static void ObjCopy(unsigned t, unsigned cell)
{
	uint8_t buf[32];
	unsigned ty;
	const uint8_t *src = um_ppu.vram + ((t & 0x7FF) * 32u);

	cell &= 255;
	if (Eq8(ocell_src[cell], src, 32))
		return;   // the cell already shows these pixels
	Cpy8(ocell_src[cell], src, 32);
	for (ty = 0; ty < 8; ++ty) {
		uint32_t r = Row4(t & 0x7FF, ty);

		buf[ty * 4] = (uint8_t) (r >> 24);
		buf[ty * 4 + 1] = (uint8_t) (r >> 16);
		buf[ty * 4 + 2] = (uint8_t) (r >> 8);
		buf[ty * 4 + 3] = (uint8_t) r;
	}
	LP_TileQueue((OBJ_WIN * 256u + cell) * 32u, buf, 32);
}

static void QuadFree(unsigned q)
{
	unsigned j;

	if (q_type[q] == 1) {
		o16[q_key[q][0]] = 0;
	} else if (q_type[q] == 2) {
		for (j = 0; j < 4; ++j)
			if (q_sub[q] & (1u << j))
				o8[q_key[q][j]] = 0;
	}
	q_type[q] = 0;
	q_sub[q] = 0;
}

static void ObjFlush(void)
{
	memset(q_type, 0, sizeof q_type);
	memset(q_sub, 0, sizeof q_sub);
	memset(o8, 0, sizeof o8);
	memset(o16, 0, sizeof o16);
}

// Free every quad no sprite of this frame has used.
static int ObjEvict(void)
{
	unsigned q;
	int freed = 0;

	for (q = 0; q < NQUAD; ++q)
		if (q_type[q] && q_frame[q] != obj_frame) {
			QuadFree(q);
			freed = 1;
		}
	return freed;
}

// Window cell of SNES tile t as an 8x8 (big = 0) or 16x16 sprite; -1 if
// the window is full.
LP_RAMFUNC static int ObjTile(unsigned t, int big)
{
	unsigned q, j, tries;

	if (big) {
		if (o16[t]) {
			q = (o16[t] & 0x7FFF) >> 2;
			q_frame[q] = obj_frame;
			return (int) QuadCell(q, 0);
		}
	} else if (o8[t]) {
		unsigned v = o8[t] & 0x7FFF;

		q_frame[v >> 2] = obj_frame;
		return (int) QuadCell(v >> 2, v & 3);
	}
	for (tries = 0; tries < 2; ++tries) {
		if (!big) {
			for (q = 0; q < NQUAD; ++q)
				if (q_type[q] == 2 && q_sub[q] != 0x0F)
					goto group;
		}
		for (q = 0; q < NQUAD; ++q)
			if (!q_type[q])
				break;
		if (q < NQUAD) {
			if (big) {
				q_type[q] = 1;
				q_key[q][0] = (uint16_t) t;
				q_frame[q] = obj_frame;
				o16[t] = (uint16_t) (0x8000 | (q << 2));
				ObjCopy(t, QuadCell(q, 0));
				ObjCopy(t + 1, QuadCell(q, 1));
				ObjCopy(t + 16, QuadCell(q, 2));
				ObjCopy(t + 17, QuadCell(q, 3));
				return (int) QuadCell(q, 0);
			}
			q_type[q] = 2;
			q_sub[q] = 0;
			goto group;
		}
		if (!ObjEvict())
			break;
	}
	return -1;
group:
	for (j = 0; j < 4; ++j)
		if (!(q_sub[q] & (1u << j)))
			break;
	q_sub[q] |= (uint8_t) (1u << j);
	q_key[q][j] = (uint16_t) t;
	q_frame[q] = obj_frame;
	o8[t] = (uint16_t) (0x8000 | (q << 2) | j);
	ObjCopy(t, QuadCell(q, j));
	return (int) QuadCell(q, j);
}

// SNES VRAM pages written this frame: copy the cached tiles in them again.
LP_RAMFUNC static void ObjDirty(void)
{
	unsigned k, i;

	for (k = 0; k < ndpage; ++k) {
		unsigned p = dpage[k], t0 = p * 8;

		for (i = 0; i < 8; ++i) {
			unsigned t = t0 + i;

			if (o8[t]) {
				unsigned v = o8[t] & 0x7FFF;

				ObjCopy(t, QuadCell(v >> 2, v & 3));
			}
		}
		// A 16x16 sprite cached from tile o holds o, o + 1, o + 16 and
		// o + 17 (cells 0-3): those in this page's tiles t0..t0+7 come
		// from the origins t0-1..t0+7 (cells 0, 1) and t0-17..t0-9 (cells
		// 2, 3), 18 look-ups instead of 32. (The tiles go to the queue in
		// another order than before; each is its own cell.)
		for (i = 0; i < 9; ++i) {
			unsigned o = (t0 - 1u + i) & 0x7FFu;

			if (o16[o]) {
				unsigned q = (o16[o] & 0x7FFFu) >> 2;

				if (i >= 1)
					ObjCopy(o, QuadCell(q, 0));
				if (i <= 7)
					ObjCopy(o + 1u, QuadCell(q, 1));
			}
			o = (t0 - 17u + i) & 0x7FFu;
			if (o16[o]) {
				unsigned q = (o16[o] & 0x7FFFu) >> 2;

				if (i >= 1)
					ObjCopy(o + 16u, QuadCell(q, 2));
				if (i <= 7)
					ObjCopy(o + 17u, QuadCell(q, 3));
			}
		}
	}
}

// A sprite whose palette found no slot left in its engine (4 a engine).
// The SNES draws all 8 OBJ palettes; the Loopy's priority-2 engine (OBJ1,
// screen A) and priority-3 engine (OBJ0, screen B) take 4 each (V7). Such
// a sprite takes slot 0, the wrong colours, unless ObjMoves can put its
// palette's sprites in the other engine without changing a pixel.
static struct {
	uint8_t eng, pal, box, pos, done, attr, n;
	uint16_t sx, y9, cell;
} ov[128];
static unsigned nov;
// Every visible sprite's OAM index this frame, in the order drawn: one
// byte a sprite, the only cost the moves put on every frame (ObjMoves,
// in the few frames with a sprite in ov, works the boxes out from OAM).
static uint8_t vidx[128];
// ObjMoves': each visible sprite's box on screen, whether it belongs to
// the group being placed, its engine as placed so far, and whether it
// still waits in ov.
static int16_t vx[128], vy[128];
static uint8_t vn[128], vgrp[128];
static uint8_t veng[128], vwait[128];
// Each sprite's palette, engine and place in that engine's entries as
// ObjFrame left them (ObjSwap).
static uint8_t vpal[128], vorig[128], vpos[128];
#ifdef UM_HOST
// Groups ObjMoves kept, by why: no slot in the other engine, a BG1 high
// cell, overlapping a sprite still waiting, overlapping in the wrong order.
unsigned long um_sv_keep_why[4];
#endif

// Whether a BG1 high-priority cell lies under, or a cell's width around,
// the part on screen of the box at (x, y), n pixels square. Screen line y
// shows map line y + v0 + 1 (the layer is scrolled so, LP_Bg1Scroll), with
// BG1's scroll from line 0 as the layer is drawn. Unknown means yes.
static int Bg1HighUnder(int x, int y, unsigned n)
{
	int x0 = x, y0 = y, x1 = x + (int) n, y1 = y + (int) n;
	unsigned wide = bg1_sc & 1, cy, cx, cy1, cx1;

	if (!bg1_ok)
		return 1;
	if (x0 < 0)
		x0 = 0;
	if (y0 < 0)
		y0 = 0;
	if (x1 > W)
		x1 = W;
	if (y1 > H)
		y1 = H;
	if (x0 >= x1 || y0 >= y1)
		return 0;
	// The map cells those screen pixels show: (x + h0, y + v0 + 1), as the
	// layer is scrolled (the picture matches the reference's, so this
	// is the mapping it draws with).
	cy1 = (unsigned) (y1 - 1 + ln_v0 + 1) >> 3;
	cx1 = (unsigned) (x1 - 1 + ln_h0) >> 3;
	for (cy = (unsigned) (y0 + ln_v0 + 1) >> 3; cy <= cy1; ++cy)
		for (cx = (unsigned) (x0 + ln_h0) >> 3; cx <= cx1; ++cx) {
			unsigned r = cy & 31, c = cx & 63;
			unsigned idx = c < 32 ? r * 32 + c : (wide ? 0x400u : 0u) + r * 32 + (c - 32);

			if (bg1_sw[idx] & 0x2000)
				return 1;
		}
	return 0;
}

// Whether the sprites marked in vgrp can go to engine T without changing a
// pixel: none over a BG1 high-priority cell, and every overlap with another
// sprite comes out in the SNES's order there (ObjMoves below).
static int ObjGroupFree(unsigned nv, unsigned T)
{
	unsigned bm, b;

	for (bm = 0; bm < nv; ++bm) {
		if (!vgrp[bm])
			continue;
		if (Bg1HighUnder(vx[bm], vy[bm], vn[bm]))
			return 0;
		for (b = 0; b < nv; ++b) {
			if (vgrp[b] || !(vx[b] < vx[bm] + vn[bm] && vx[bm] < vx[b] + vn[b] &&
			                 vy[b] < vy[bm] + vn[bm] && vy[bm] < vy[b] + vn[b]))
				continue;
			if (vwait[b] || ((T == 0 && veng[b] == 1) ? !(bm < b) : !(b < bm)))
				return 0;
		}
	}
	return 1;
}

// The sprites ObjFrame left without a slot (ov): a palette's group of them
// goes to the other engine when that engine has a slot for the palette
// and none of them overlaps another sprite or a BG1 high-priority cell.
// Then no pixel changes: the two engines differ only in where they stand
// against those (OBJ1 under BG1's high cells and every OBJ0 sprite, OBJ0
// over them; both under the HUD and over everything else), and within the
// group the order of OAM is kept. Otherwise they keep slot 0 as before.
static void ObjMoves(uint32_t ent[2][128], unsigned cnt[2], uint8_t pals[2][4], uint8_t npal[2],
                     unsigned nv, const uint8_t *osz)
{
	static uint8_t gone[2][128];
	unsigned k, m, b, e, i;
	int any = 0;

	unsigned at[2] = { 0, 0 };

	memset(gone, 0, sizeof gone);
	// The boxes, as ObjFrame saw each sprite (its tests passed), and where
	// it put each: one entry a sprite, in this order.
	for (b = 0; b < nv; ++b) {
		unsigned idx = vidx[b], hb = um_ppu.oam[0x200 + (idx >> 2)] >> ((idx & 3) * 2);
		const uint8_t *o = um_ppu.oam + idx * 4;
		unsigned sx = o[0] | ((hb & 1) << 8), sy = o[1];

		vx[b] = (int16_t) (sx >= 256 ? (int) sx - 512 : (int) sx);
		vy[b] = (int16_t) (sy >= H ? (int) sy - 256 : (int) sy);
		vn[b] = osz[(hb >> 1) & 1];
		veng[b] = ((o[3] >> 4) & 3) == 3 ? 0 : 1;
		vorig[b] = veng[b];
		vpos[b] = (uint8_t) at[veng[b]]++;
		vpal[b] = (o[3] >> 1) & 7;
		vgrp[b] = 0;
		vwait[b] = 0;
	}
	for (k = 0; k < nov; ++k)
		vwait[ov[k].box] = 1;
	for (k = 0; k < nov; ++k) {
		unsigned E = ov[k].eng, P = ov[k].pal, T = E ^ 1u, slot, members = 0;
		int ok = 1, swapped = 0;

		if (ov[k].done)
			continue;
		for (slot = 0; slot < npal[T] && pals[T][slot] != P; ++slot)
			;
		if (slot == npal[T] && npal[T] >= 4) {
			ok = 0;
#ifdef UM_HOST
			++um_sv_keep_why[0];
#endif
		}
		for (m = k; m < nov; ++m)
			if (!ov[m].done && ov[m].eng == E && ov[m].pal == P)
				vgrp[ov[m].box] = 1;
		for (m = k; ok && m < nov; ++m) {
			unsigned bm;

			if (ov[m].done || ov[m].eng != E || ov[m].pal != P)
				continue;
			bm = ov[m].box;
			if (Bg1HighUnder(vx[bm], vy[bm], vn[bm])) {
				ok = 0;
#ifdef UM_HOST
				++um_sv_keep_why[1];
#endif
				break;
			}
			for (b = 0; b < nv; ++b) {
				if (vgrp[b] || !(vx[b] < vx[bm] + vn[bm] && vx[bm] < vx[b] + vn[b] &&
				                 vy[b] < vy[bm] + vn[bm] && vy[bm] < vy[b] + vn[b]))
					continue;
				// Overlapping b, the move keeps the SNES's stacking
				// (earlier in OAM order on top) only so: in engine 0 it
				// would stand over every sprite of engine 1 and, put
				// last, under those of engine 0; in engine 1 under all
				// of both. A sprite still waiting has no place yet.
				if (vwait[b] || ((T == 0 && veng[b] == 1) ? !(bm < b) : !(b < bm))) {
					ok = 0;
#ifdef UM_HOST
					++um_sv_keep_why[vwait[b] ? 2 : 3];
#endif
					break;
				}
			}
			if (!ok)
				break;
		}
		if (ok && slot == npal[T])
			pals[T][npal[T]++] = (uint8_t) P;
		if (!ok) {
			// They cannot move. Free them a slot where they are instead:
			// another palette's sprites in E that can all go to T without
			// changing a pixel go, and P takes their slot. P's sprites keep
			// their places in E, now in their own colours.
			unsigned q;

			for (m = k; m < nov; ++m)
				if (!ov[m].done && ov[m].eng == E && ov[m].pal == P) {
					vgrp[ov[m].box] = 0;
					vwait[ov[m].box] = 0;
				}
			for (q = 0; q < npal[E] && !swapped; ++q) {
				unsigned Q = pals[E][q], qt, n = 0, mine = 1;

				for (qt = 0; qt < npal[T] && pals[T][qt] != Q; ++qt)
					;
				if (qt == npal[T] && npal[T] >= 4)
					continue;
				for (b = 0; b < nv; ++b) {
					vgrp[b] = veng[b] == E && vpal[b] == Q;
					// Only sprites still at the places ObjFrame gave them.
					if (vgrp[b] && (vorig[b] != E || gone[E][vpos[b]]))
						mine = 0;
					n += vgrp[b];
				}
				if (mine && n && ObjGroupFree(nv, T)) {
					if (qt == npal[T])
						pals[T][npal[T]++] = (uint8_t) Q;
					for (b = 0; b < nv; ++b)
						if (vgrp[b]) {
							ent[T][cnt[T]++] = (ent[E][vpos[b]] & ~(3u << 12)) | ((uint32_t) qt << 12);
							gone[E][vpos[b]] = 1;
							veng[b] = (uint8_t) T;
						}
					pals[E][q] = (uint8_t) P;
					for (m = k; m < nov; ++m)
						if (!ov[m].done && ov[m].eng == E && ov[m].pal == P)
							ent[E][ov[m].pos] = (ent[E][ov[m].pos] & ~(3u << 12)) | ((uint32_t) q << 12);
					lp_sv_stats.obj_swapped += n;
					swapped = 1;
					any = 1;
				}
				for (b = 0; b < nv; ++b)
					vgrp[b] = 0;
			}
		}
		for (m = k; m < nov; ++m) {
			if (ov[m].done || ov[m].eng != E || ov[m].pal != P)
				continue;
			vgrp[ov[m].box] = 0;
			vwait[ov[m].box] = 0;
			ov[m].done = 1;
			++members;
			if (ok) {
				veng[ov[m].box] = (uint8_t) T;
				gone[E][ov[m].pos] = 1;
				ent[T][cnt[T]++] = LP_OAM_ENTRY(ov[m].sx, ov[m].y9,
				                                ov[m].n == 16 ? LP_OBJ_16X16 : LP_OBJ_8X8, slot,
				                                (ov[m].attr >> 6) & 1, (ov[m].attr >> 7) & 1,
				                                ov[m].cell);
				any = 1;
			}
		}
		if (ok)
			lp_sv_stats.obj_moved += members;
		else if (!swapped)
			lp_sv_stats.obj_pal += members;
#ifdef UM_HOST
		// VID_MOVEDBG=frame: the groups and every box, that frame.
		if (getenv("VID_MOVEDBG") && strtoul(getenv("VID_MOVEDBG"), NULL, 0) == um_frame) {
			fprintf(stderr, "frame %lu: palette %u engine %u -> %u: %s (%u sprites)\n", um_frame, P, E, T,
			        ok ? "moved" : swapped ? "kept, a slot freed" : "kept", members);
			if (k == 0)
				for (b = 0; b < nv; ++b)
					fprintf(stderr, "  box %u: x %d y %d n %u\n", b, vx[b], vy[b], vn[b]);
			for (m = 0; m < nov; ++m)
				if (ov[m].eng == E && ov[m].pal == P)
					fprintf(stderr, "  member box %u\n", ov[m].box);
		}
#endif
	}
	if (!any)
		return;
	for (e = 0; e < 2; ++e) {
		unsigned w = 0;

		for (i = 0; i < cnt[e]; ++i)
			if (!gone[e][i])
				ent[e][w++] = ent[e][i];
		cnt[e] = w;
	}
}

LP_RAMFUNC static void ObjFrame(int full)
{
	static const uint8_t sizes[8][2] = {
		{ 8, 16 }, { 8, 32 }, { 8, 64 }, { 16, 32 }, { 16, 64 }, { 32, 64 }, { 16, 32 }, { 16, 32 },
	};
	uint32_t ent[2][128];
	uint8_t pals[2][4], npal[2] = { 0, 0 };
	unsigned cnt[2] = { 0, 0 };
	unsigned first, e, i, s, nv = 0;
	uint8_t obsel = um_ppu.reg[0x01];
	unsigned base = (unsigned) (obsel & 7) << 13;
	unsigned ofs2 = ((unsigned) ((obsel >> 3) & 3) + 1) << 13;
	unsigned nmax = sizes[(obsel >> 5) & 7][1];

	++obj_frame;
	nov = 0;
	VPROF(8);
	if (full)
		ObjFlush();
	else
		ObjDirty();
	VPROF(6);
	if (!(ln_or & 0x10)) {
		ObjHideAll();
		return;
	}
	first = (um_ppu_obj_rotation && (um_ppu.reg[0x03] & 0x80)) ? ((unsigned) (um_ppu.oam_reload >> 1) & 0x7F) : 0;
	const uint8_t *oam = um_ppu.oam;
	const uint8_t *osz = sizes[(obsel >> 5) & 7];
	unsigned ymax = 256u - nmax;    // o[1] + nmax <= 256, without the add
	unsigned pass, idx;
	const uint8_t *o;

	// first..127 then 0..first-1: the same order as (first + k) & 127
	// with neither the wrap nor the entry's address worked out again
	// for each of the 128 slots.
	for (pass = 0; pass < 2; ++pass)
	for (idx = pass ? 0 : first, o = oam + idx * 4; idx < (pass ? first : 128u); ++idx, o += 4) {
		unsigned hib, hb;

		// Hidden (the game parks sprites at Y = $E0): below the screen
		// whatever the size.
		unsigned sy = o[1];

		if (sy >= H && sy <= ymax)
			continue;
		// The size/X-high pair, without a shift by a variable amount
		// (a libgcc call on the SH-1).
		hb = um_ppu.oam[0x200 + (idx >> 2)];
		switch (idx & 3) {
		case 0: hib = hb & 3; break;
		case 1: hib = (hb >> 2) & 3; break;
		case 2: hib = (hb >> 4) & 3; break;
		default: hib = (hb >> 6) & 3; break;
		}
		unsigned sx = o[0] | ((hib & 1) << 8);
		unsigned attr = o[3];
		unsigned tile = o[2] | ((attr & 1) << 8);
		unsigned n = osz[(hib >> 1) & 1];
		unsigned y9, t, eng, prio, pal;
		int cell;

		if (sy >= H && sy + n <= 256)
			continue;
		if (sx >= 256 && sx + n <= 512)
			continue;
		if (n != 8 && n != 16) {
			++lp_sv_stats.obj_size;
			continue;
		}
		y9 = sy < H ? sy : (sy | 0x100);
		t = ((base + ((tile & 0x100) ? ofs2 : 0) + (tile & 0xFF) * 32u) >> 5) & 0x7FF;
		cell = ObjTile(t, n == 16);
		if (cell < 0) {
			++lp_sv_stats.obj_cache;
			continue;
		}
		prio = (attr >> 4) & 3;
		if (prio < 2)
			++lp_sv_stats.obj_low;
		eng = prio == 3 ? 0 : 1;
		pal = (attr >> 1) & 7;
		for (s = 0; s < npal[eng]; ++s)
			if (pals[eng][s] == pal)
				break;
		vidx[nv] = (uint8_t) idx;   // for the moves below
		if (s == npal[eng]) {
			if (npal[eng] < 4) {
				pals[eng][npal[eng]++] = (uint8_t) pal;
			} else {
				// No slot left: slot 0 for now, perhaps the other
				// engine below.
				s = 0;
				ov[nov].eng = (uint8_t) eng;
				ov[nov].pal = (uint8_t) pal;
				ov[nov].box = (uint8_t) nv;
				ov[nov].pos = (uint8_t) cnt[eng];
				ov[nov].done = 0;
				ov[nov].sx = (uint16_t) sx;
				ov[nov].y9 = (uint16_t) y9;
				ov[nov].attr = (uint8_t) attr;
				ov[nov].n = (uint8_t) n;
				ov[nov].cell = (uint16_t) cell;
				++nov;
			}
		}
		++nv;
		// LP_OAM_ENTRY's fields, put together from what is known of them:
		// sx < $200, y9 < $200, s < 4, the flips are the attribute's top two
		// bits in place (<< 8), and each half is built apart (a shift by
		// 16 is one instruction on the SH-1; the macro's 24 is two).
		ent[eng][cnt[eng]++] = ((uint32_t) ((y9 & 0xFFu) | (((unsigned) cell & 0xFFu) << 8)) << 16) |
		                       sx | ((y9 & 0x100u) << 1) | (n == 16 ? LP_OBJ_16X16 << 10 : 0u) | (s << 12) |
		                       ((attr & 0xC0u) << 8);
	}
	if (nov)
		ObjMoves(ent, cnt, pals, npal, nv, osz);
	for (e = 0; e < 2; ++e)
		for (s = npal[e]; s < 4; ++s)
			pals[e][s] = 0;
	LP_ObjConfig(cnt[1], OBJ_WIN, OBJ_WIN);
	LP_ObjSubpal(0, 8u + pals[0][0], 8u + pals[0][1], 8u + pals[0][2], 8u + pals[0][3]);
	LP_ObjSubpal(1, 8u + pals[1][0], 8u + pals[1][1], 8u + pals[1][2], 8u + pals[1][3]);
	VPROF(9);
	{
		unsigned n1 = cnt[1], n0 = cnt[0], last = n1 + n0;

		for (i = 0; i < n1; ++i)
			if (ent[1][i] != oam_prev[i]) {
				oam_prev[i] = ent[1][i];
				LP_OamSet(i, ent[1][i]);
			}
		for (i = 0; i < n0; ++i)
			if (ent[0][i] != oam_prev[n1 + i]) {
				oam_prev[n1 + i] = ent[0][i];
				LP_OamSet(n1 + i, ent[0][i]);
			}
		// Every slot above the ones staged last frame is hidden
		// already, so only the slots this frame gave up are written.
		for (i = last; i < oam_n; ++i)
			if (oam_prev[i] != LP_OAM_HIDDEN) {
				oam_prev[i] = LP_OAM_HIDDEN;
				LP_OamSet(i, LP_OAM_HIDDEN);
			}
		oam_n = last;
		obj_all_hidden = last == 0;
	}
}

// --- the spotlight, per frame ---------------------------------------------------------

static uint32_t spot_sig;          // the sprites the lit lines were drawn for
static uint32_t spot_pal_gen;      // pal_gen the slots were last written after

// The sprite table, the sprite registers and the rotation start, folded.
static uint32_t SpotSig(void)
{
	const uint8_t *o = um_ppu.oam;
	uint32_t h = 0x811C9DC5u;
	unsigned k;

	for (k = 0; k < 0x220; ++k)
		h = ((h << 5) | (h >> 27)) ^ o[k];
	h = ((h << 5) | (h >> 27)) ^ um_ppu.reg[0x01];
	h = ((h << 5) | (h >> 27)) ^ (um_ppu.reg[0x03] & 0x80u);
	h = ((h << 5) | (h >> 27)) ^ (um_ppu.oam_reload & 0x1FEu);
	return h;
}

// Did the game write a VRAM page the sprites' pixels were read from this
// frame (GrabDirty's pages, 256 bytes each)? Only those: the sketch's
// map is rewritten every frame (82:DDC8-DDEA) inside the first name table.
static int SpotCharsWritten(void)
{
	unsigned k;

	for (k = 0; k < ndpage; ++k) {
		unsigned p = dpage[k];

		if (spot_pages[p >> 5] & (1u << (p & 31)))
			return 1;
	}
	return 0;
}

// Every line of bitmap 0 drawn again (BmpFrame redraws a line whose
// signature differs from what it shows).
static void SpotRedraw(void)
{
	unsigned y;

	for (y = 0; y < H; ++y)
		bmp2.sig[y] = SIG_BAD;
	++bmp2.gen;
}

// Before BmpFrame: whether this frame's BG2 is lit, and if what lights it
// changed, every line again with fresh slots.
__attribute__((noinline)) static void SpotFrame(unsigned br)
{
	uint8_t cgwsel = um_ppu.reg[0x30], cgadsub = um_ppu.reg[0x31];
	int want = 0;
	uint32_t sig;

	if ((cgadsub & 0x3F) || (cgwsel & 0xC0) == 0xC0) {
		if (cgadsub == 0x02 && (cgwsel & 0xF3) == 0x02 && um_ppu.reg[0x2D] == 0x10 &&
		    !(um_ppu.coldata[0] | um_ppu.coldata[1] | um_ppu.coldata[2]))
			want = 1;
		else
			++lp_sv_stats.math_other;
	}
	if (!want) {
		if (spot_on) {
			// Back to unlit lines, and entries 128-255 back to CGRAM.
			spot_on = 0;
			SpotRedraw();
			pal_cg = 0xFFFFFFFFu;
			Palette(br);
		}
		return;
	}
	++lp_sv_stats.spot_frames;
	sig = SpotSig();
	if (!spot_on || sig != spot_sig || SpotCharsWritten()) {
		spot_on = 1;
		spot_sig = sig;
		spot_n = 0;
		spot_last = 0xFFFFu;
		spot_pal_new = 1;
		memset(spot_pages, 0, sizeof spot_pages);
		SpotRedraw();
	}
}

// After BmpFrame: the slots' colours, CGRAM i + CGRAM j per channel,
// saturated, then the brightness, as Palette() does for the rest.
__attribute__((noinline)) static void SpotPalette(unsigned br)
{
	const uint8_t *s = scale[br];
	unsigned k;

	if (!spot_on || (!spot_pal_new && spot_pal_gen == pal_gen))
		return;
	spot_pal_new = 0;
	spot_pal_gen = pal_gen;
	for (k = 0; k < spot_n; ++k) {
		unsigned i = spot_key[k] >> 8, j = spot_key[k] & 0xFFu;
		unsigned a = um_ppu.cgram[2 * i] | (um_ppu.cgram[2 * i + 1] << 8);
		unsigned b = um_ppu.cgram[2 * j] | (um_ppu.cgram[2 * j + 1] << 8);
		unsigned r = (a & 31) + (b & 31);
		unsigned g = ((a >> 5) & 31) + ((b >> 5) & 31);
		unsigned bl = ((a >> 10) & 31) + ((b >> 10) & 31);

		if (r > 31)
			r = 31;
		if (g > 31)
			g = 31;
		if (bl > 31)
			bl = 31;
		LP_PalSet(128u + k, (uint16_t) ((s[r] << 10) | (s[g] << 5) | s[bl]));
	}
}

// --- the controls on the pause screen (the owner's request, 2026-11-28) ------------
//
// While the game is paused ($0202 bit 9, set at 80:EAD2, cleared at
// 80:EB28): "A:CYCLE UI" two rows below the pause's PAUSE! (BG3 row 14,
// lines 112-119, from map $05CD: column 13), where the Loopy's A steps
// the HUD's place (platform/lp_snespad.c); and in the lower left
// CONTROLS over the controls. In the game's own font (ROM 9B:C223, the
// title's, ASCII for the capitals, docs/disasm.md "Text"; read from the
// ROM, since in play its tiles are not in VRAM) and the HUD's colours (BG3
// palette 4). The letters go into bitmap 2, BG3's image, above the field,
// as its lines are drawn, lines BG3 does not show as well; those lines are
// drawn again when the pause starts and ends. (A first try put the
// controls beside the title's menu; the owner moved them here.) Not under
// `umhost vidcmp` unless UM_HELP=1: the reference has no such thing.
int lp_snesvid_help = 1;

#define HELP_LINES 6u
#define HELP_CB 16u     // BG3 palette 4, the HUD's: CGRAM 16-19
// D:REPLAY MENU two rows above PAUSE! (the owner, after the replay menu's
// labels went English: D while paused opens it, lp_snespad.c; first asked
// for R, which pans the camera there), A:CYCLE UI two rows below, centred
// on it; the controls in the lower left.
static const uint8_t help_x[HELP_LINES] = { 76, 88, 16, 16, 16, 16 };
static const uint8_t help_y[HELP_LINES] = { 96, 128, 168, 180, 188, 196 };
static const char *const help_text[HELP_LINES] = {
	"D:REPLAY MENU", "A:CYCLE UI", "CONTROLS", "D-PAD:MOVE", "B/C:CAST", "A/D:JUMP",
};

// The font's code for character ch (0: a blank).
static unsigned HelpCode(char ch)
{
	if (ch >= 'A' && ch <= 'Z')
		return (unsigned) ch;
	if (ch >= '0' && ch <= '9')
		return 0x60u + (unsigned) (ch - '0');
	switch (ch) {
	case ':': return 0x6B;
	case '/': return 0x6C;
	case '-': return 0x10;   // the long dash, the font's only one
	default: return 0;
	}
}

// Letters over pixels x0..x1-1 of bitmap 2's line y.
static void HelpLine(unsigned y, uint8_t *line, unsigned x0, unsigned x1)
{
	const uint8_t *font = um_rombank[0x9Bu & 0x3Fu] + (0xC223u - 0x8000u);
	unsigned t;

	for (t = 0; t < HELP_LINES; ++t) {
		unsigned gy = y - help_y[t], x = help_x[t], i;
		const char *s = help_text[t];

		if (gy >= 8)
			continue;
		for (i = 0; s[i] && x + 8 <= W; ++i, x += 8) {
			unsigned c = HelpCode(s[i]), q;
			const uint8_t *g;
			uint8_t px[8];

			if (!c || x + 8 <= x0 || x >= x1)
				continue;
			g = font + 16u * (c - 2u) + 2u * gy;
			Unpack(nib[g[0]] | (nib[g[1]] << 1), px);
			for (q = 0; q < 8; ++q)
				if (px[q] && x + q >= x0 && x + q < x1)
					line[x + q] = (uint8_t) (HELP_CB + px[q]);
		}
	}
}

// The lines the letters lie on, drawn again.
static void HelpRedraw(void)
{
	unsigned t, k;

	for (t = 0; t < HELP_LINES; ++t)
		for (k = 0; k < 8; ++k)
			bmp3.sig[help_y[t] + k] = SIG_BAD;
	++bmp3.gen;
}

// Each frame, before BG3's image: shown while the game is paused, with no
// REPLAY menu up (src/snes/hand.c) and play's HDMA head on the screen (the
// menu's own is up for a frame after its teardown starts).
__attribute__((noinline)) static void HelpFrame(void)
{
	int want = lp_snesvid_help && (um_wram[0x0203] & 0x02) && !um_replay_menu && ls->playhead;

	if (want != help_on) {
		help_on = (uint8_t) want;
		HelpRedraw();
	}
}

// --- frame ---------------------------------------------------------------------------

static uint8_t was_blank;

void LP_SnesVideoInit(void)
{
	Tables();
	LP_VideoSnesMode();
	memset(&lp_sv_stats, 0, sizeof lp_sv_stats);
	memset(&bmp2, 0, sizeof bmp2);
	memset(&bmp3, 0, sizeof bmp3);
	bmp2.bg = 1;
	bmp2.row0 = 0;
	bmp3.bg = 2;
	bmp3.row0 = 0x10000u;
	bmp3.strip_ok = 1;
	LP_BmLayer(0, 0, 0, 0, 0, W - 1, H - 1);
	LP_BmLayer(1, 0, 0, 0, 0, W - 1, H - 1);
	LP_BmLayer(2, 0, 0x100, 0, 0, W - 1, H - 1);
	LP_BmLayer(3, 0, 0x100, 0, 0, W - 1, 0);
	Bg1Flush();
	ObjFlush();
	ObjHideAll();
	LP_VideoDisplay(LAYER_SCREENS, SCREENPRIO_SV, BLEND_SV);
	pal_cg = 0xFFFFFFFFu;
	pal_br = -1;
	spot_on = 0;
	spot_n = 0;
	spot_last = 0xFFFFu;
	LinesForget();
	was_blank = 1;
}

LP_RAMFUNC void LP_SnesVideoFrame(void)
{
	uint8_t r0 = um_ppu.reg[0x00];
	unsigned layers;
	int full;

	VPROF(0);
	if (r0 & 0x80) {
		// Forced blank: black, and keep the VRAM writes for the rebuild.
		Palette(0);
		if (!was_blank)
			ObjHideAll();
		was_blank = 1;
		return;
	}
	Palette(r0 & 15);
	if ((um_ppu.reg[0x05] & 7) != 1) {
		++lp_sv_stats.mode;
		LP_VideoDisplay(LAYER_SCREENS, SCREENPRIO_SV, BLEND_SV);
		ObjHideAll();
		was_blank = 1;
		return;
	}
	++lp_sv_stats.frames;
	full = was_blank;
	was_blank = 0;
	GrabDirty();
	if (full) {
		++lp_sv_stats.full;
		ndpage = 0;
		LinesForget();
	}
	SpotFrame(r0 & 15);
	VPROF(1);
	Lines();
	VPROF(3);
	Bg1Frame(full);
	VPROF(4);
	HelpFrame();
	BmpFrame(&bmp2, full);
	SpotPalette(r0 & 15);
	VPROF(5);
	BmpFrame(&bmp3, full);
	VPROF(6);
	ObjFrame(full);

	layers = LAYER_SCREENS | LAYER_OBJ0 | LAYER_OBJ1;
	if (bg1_ok)
		layers |= LAYER_BG0 | LAYER_BG1;
	if (bmp2.on)
		layers |= LAYER_BM0;
	if (bmp3.on)
		layers |= LAYER_BM2;
	if (bmp3.strip_on)
		layers |= LAYER_BM3;
	LP_VideoDisplay((uint16_t) layers, SCREENPRIO_SV, BLEND_SV);
	UM_PROF_SET(0);
}
