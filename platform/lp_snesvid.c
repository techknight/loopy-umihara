// Umihara Kawase for the Casio Loopy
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

#include "lp_platform.h"
#include "lp_video.h"
#include "lp_snesvid.h"

#include "snes/bus.h"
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

int lp_snesvid_water;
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
// cartridge on the Loopy, three bus cycles an opcode).
static inline int Eq8(const uint8_t *a, const uint8_t *b, unsigned n)
{
	while (n--)
		if (*a++ != *b++)
			return 0;
	return 1;
}

static inline void Cpy8(uint8_t *d, const uint8_t *s, unsigned n)
{
	while (n--)
		*d++ = *s++;
}

static inline uint16_t VWord(uint32_t a)
{
	a = (a * 2u) & 0xFFFFu;
	return (uint16_t) (um_ppu.vram[a] | (um_ppu.vram[(a + 1u) & 0xFFFFu] << 8));
}

// Row ty of 4bpp tile t (VRAM bytes t*32) as eight nibbles.
static inline uint32_t Row4(unsigned t, unsigned ty)
{
	const uint8_t *v = um_ppu.vram;
	unsigned o = (t * 32u + 2u * ty) & 0xFFFFu;

	return nib[v[o]] | (nib[v[(o + 1u) & 0xFFFFu]] << 1) | (nib[v[(o + 16u) & 0xFFFFu]] << 2) |
	       (nib[v[(o + 17u) & 0xFFFFu]] << 3);
}

// Row ty of 2bpp tile t (VRAM bytes t*16).
static inline uint32_t Row2(unsigned t, unsigned ty)
{
	const uint8_t *v = um_ppu.vram;
	unsigned o = (t * 16u + 2u * ty) & 0xFFFFu;

	return nib[v[o]] | (nib[v[(o + 1u) & 0xFFFFu]] << 1);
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
}

// --- palette ---------------------------------------------------------------------

static uint32_t pal_cg = 0xFFFFFFFFu;
static int pal_br = -1;

static void Palette(unsigned br)
{
	const uint8_t *s = scale[br];
	unsigned i;

	if (um_ppu.cg_writes == pal_cg && (int) br == pal_br)
		return;
	pal_cg = um_ppu.cg_writes;
	pal_br = (int) br;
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

static uint8_t ln_main[H];
static uint16_t ln_h[3][H], ln_v[3][H];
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
	uint32_t dgen[2];         // image generation the decision was made for
	uint8_t dkind[2];         // 0: nothing to draw; 1: the strip, dreg
	uint16_t dreg[2][4];      // BM3 scrollx, scrolly, screeny, height - 1
} LSlot;
static LSlot lslot[LSLOTS];
static LSlot *ls = lslot;

static void LinesForget(void)
{
	unsigned k;

	for (k = 0; k < LSLOTS; ++k) {
		lslot[k].n = ~0u;
		lslot[k].dgen[0] = lslot[k].dgen[1] = ~0u;
	}
}

LP_RAMFUNC static void HdmaApply(unsigned e, unsigned y0, unsigned y1)
{
	unsigned reg = ev[e].reg, mode = ev[e].mode, y;
	const uint8_t *d = ev[e].d;

	switch (reg) {
	case 0x2C:
		for (y = y0; y < y1; ++y)
			ln_main[y] = d[0];
		break;
	case 0x0D: case 0x0F: case 0x11: {
		unsigned bg = (reg - 0x0D) / 2;
		uint16_t hv = (uint16_t) ((d[0] | (d[1] << 8)) & 0x3FF);
		uint16_t vv = (uint16_t) ((d[2] | (d[3] << 8)) & 0x3FF);

		if (mode == 2 || mode == 3)
			for (y = y0; y < y1; ++y)
				ln_h[bg][y] = hv;
		if (mode == 3)
			for (y = y0; y < y1; ++y)
				ln_v[bg][y] = vv;
		break;
	}
	case 0x0E: case 0x10: case 0x12: {
		unsigned bg = (reg - 0x0E) / 2;
		uint16_t vv = (uint16_t) ((d[0] | (d[1] << 8)) & 0x3FF);

		if (mode == 2)
			for (y = y0; y < y1; ++y)
				ln_v[bg][y] = vv;
		break;
	}
	default:
		break;
	}
}

// Returns 1 when the per-line values may have changed.
LP_RAMFUNC static int Lines(void)
{
	static const uint8_t len[8] = { 1, 2, 2, 4, 4, 4, 2, 4 };
	unsigned ch, n = 0, nev = 0, e, y, bg;
	int over = 0;

#define SIG(v) do { if (n < HSIG_MAX) hsig[n++] = (uint8_t) (v); else over = 1; } while (0)
	SIG(um_ppu.reg[0x2C]);
	for (bg = 0; bg < 6; ++bg) {
		SIG(um_ppu.scroll[bg]);
		SIG(um_ppu.scroll[bg] >> 8);
	}
	SIG(um_io.hdmaen);
	for (ch = 0; ch < 8; ++ch) {
		const uint8_t *c = um_io.dma[ch];
		uint32_t ptr;
		unsigned line = 0, mode, reg;

		if (!(um_io.hdmaen & (1u << ch)) || (c[0] & 0x40))
			continue;
		mode = c[0] & 7;
		reg = c[1];
		ptr = ((uint32_t) c[4] << 16) | ((uint32_t) c[3] << 8) | c[2];
		SIG(c[0]);
		SIG(reg);
		SIG(c[2]);
		SIG(c[3]);
		SIG(c[4]);
		while (line < H) {
			uint8_t count = um_rd8(ptr);
			unsigned cnt, k, b;

			SIG(count);
			if (count == 0)
				break;
			ptr = (ptr & 0xFF0000) | ((ptr + 1) & 0xFFFF);
			cnt = count & 0x7F;
			if (count & 0x80) {
				if (cnt == 0)
					cnt = 128;
				for (k = 0; k < cnt && line < H; ++k, ++line) {
					for (b = 0; b < len[mode]; ++b) {
						uint8_t v = um_rd8(ptr);

						SIG(v);
						if (nev < EV_MAX)
							ev[nev].d[b] = v;
						ptr = (ptr & 0xFF0000) | ((ptr + 1) & 0xFFFF);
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
				for (b = 0; b < len[mode]; ++b) {
					uint8_t v = um_rd8(ptr);

					SIG(v);
					if (nev < EV_MAX)
						ev[nev].d[b] = v;
					ptr = (ptr & 0xFF0000) | ((ptr + 1) & 0xFFFF);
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
	for (e = 0; e < LSLOTS; ++e)
		if (!over && lslot[e].n == n && Eq8(lslot[e].sig, hsig, n)) {
			ls = &lslot[e];
			ln_or = ls->or_;
			ln_and = ls->and_;
			return 0;
		}
	ls = (ls == &lslot[0]) ? &lslot[1] : &lslot[0];
	Cpy8(ls->sig, hsig, n);
	ls->n = over ? ~0u : n;
	ls->dgen[0] = ls->dgen[1] = ~0u;

	memset(ln_main, um_ppu.reg[0x2C], sizeof ln_main);
	for (bg = 0; bg < 3; ++bg) {
		uint16_t hv = um_ppu.scroll[bg * 2], vv = um_ppu.scroll[bg * 2 + 1];

		for (y = 0; y < H; ++y) {
			ln_h[bg][y] = hv;
			ln_v[bg][y] = vv;
		}
	}
	for (e = 0; e < nev; ++e) {
		unsigned end = (e + 1 < nev && ev[e + 1].ch == ev[e].ch) ? ev[e + 1].line : H;

		if (ev[e].line < end)
			HdmaApply(e, ev[e].line, end);
	}
	ln_or = 0;
	ln_and = 0xFF;
	for (y = 0; y < H; ++y) {
		ln_or |= ln_main[y];
		ln_and &= ln_main[y];
	}
	ls->or_ = ln_or;
	ls->and_ = ln_and;
	ls->h0 = ln_h[0][0];
	ls->v0 = ln_v[0][0];
	for (bg = 1; bg < 3; ++bg) {
		uint32_t *cur = ls->cur[bg - 1];
		uint8_t bit = (uint8_t) (1u << bg), on = 0;

		for (y = 0; y < H; ++y) {
			if (ln_main[y] & bit) {
				cur[y] = ((uint32_t) ln_h[bg][y] << 16) | ln_v[bg][y];
				on = 1;
			} else {
				cur[y] = SIG_OFF;
			}
		}
		ls->on[bg - 1] = on;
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

		any |= r;
		for (x = 0; x < 8; ++x) {
			uint8_t p = (uint8_t) ((r >> (28 - 4 * x)) & 15);

			buf[ty * 8 + x] = p ? (uint8_t) (base | p) : 0;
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
				unsigned t = p * 8 + i, pal;
				uint16_t u = tuse[t];

				if (!u)
					continue;
				for (pal = 0; pal < 8; ++pal) {
					if (!(u & (1u << pal)))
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

// Shifts by a layer's tile-size (tsh) and map-width (wsh) exponents: the
// usual values (tsh 3 or 4, wsh 5 or 6) as constant shifts, any other value
// as a plain shift, so the result is the same for every layer set-up.
#define SHR_T(b, x) ((b)->tsh == 4 ? (x) >> 4 : (b)->tsh == 3 ? (x) >> 3 : (x) >> (b)->tsh)
#define SHL_T(b, x) ((b)->tsh == 4 ? (x) << 4 : (b)->tsh == 3 ? (x) << 3 : (x) << (b)->tsh)
#define SHR_W(b, x) ((b)->wsh == 6 ? (x) >> 6 : (b)->wsh == 5 ? (x) >> 5 : (x) >> (b)->wsh)
#define SHL_W(b, x) ((b)->wsh == 6 ? (x) << 6 : (b)->wsh == 5 ? (x) << 5 : (x) << (b)->wsh)

// A packed row (pixel x in the nibble at bit 28 - 4x) as eight pixels.
static inline void Unpack(uint32_t r, uint8_t *px)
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

// Pixels x0..x1-1 of plane line py at horizontal scroll h (screen x + h =
// plane x) into out[x0..x1-1]: SNES colour index, 0 transparent.
LP_RAMFUNC static void Span(Bmp *b, unsigned py, unsigned h, uint8_t *out, unsigned x0, unsigned x1)
{
	const uint8_t *v = um_ppu.vram;
	unsigned tsz = SHL_T(b, 1u), tm = tsz - 1;
	unsigned rowbase = b->base + SHL_W(b, SHR_T(b, py));
	unsigned ty = py & tm;
	unsigned x = x0;

	lp_sv_stats.bm_px[b->bg] += x1 - x0;
	while (x < x1) {
		unsigned mx = (h + x) & b->pwm;
		unsigned tx = mx & tm;
		unsigned run = tsz - tx;
		unsigned a = ((rowbase + SHR_T(b, mx)) * 2u) & 0xFFFFu;
		unsigned w = v[a] | (v[(a + 1) & 0xFFFF] << 8);
		unsigned sy = (w & 0x8000) ? tm - ty : ty;
		unsigned t = (w & 0x3FF) + ((sy >> 3) << 4) + b->chr;
		unsigned cb, k, t0, t1;
		uint32_t r0, r1 = 0;

		if (run > x1 - x)
			run = x1 - x;
		t0 = t & b->tmask;
		if (b->bpp2) {
			cb = ((w >> 10) & 7) << 2;
			r0 = Row2(t0, sy & 7);
		} else {
			cb = ((w >> 10) & 7) << 4;
			r0 = Row4(t0, sy & 7);
		}
		b->used[t0 >> 3] |= bit8[t0 & 7];
		{
			unsigned pg = b->bpp2 ? ((t0 * 16u) & 0xFFFF) >> 8 : ((t0 * 32u) & 0xFFFF) >> 8;

			b->usedpg[pg >> 5] |= bit32[pg & 31];
		}
		if (tm == 15) {
			t1 = (t + 1) & b->tmask;
			r1 = b->bpp2 ? Row2(t1, sy & 7) : Row4(t1, sy & 7);
			b->used[t1 >> 3] |= bit8[t1 & 7];
			{
				unsigned pg = b->bpp2 ? ((t1 * 16u) & 0xFFFF) >> 8 : ((t1 * 32u) & 0xFFFF) >> 8;

				b->usedpg[pg >> 5] |= bit32[pg & 31];
			}
		}
		if (!(r0 | r1)) {
			for (k = 0; k < run; ++k)
				out[x + k] = 0;
		} else {
			uint8_t px[16];

			Unpack(r0, px);
			Unpack(r1, px + 8);
			if (w & 0x4000) {
				for (k = 0; k < run; ++k) {
					unsigned sx = tm - (tx + k);
					unsigned p = px[(sx & 8) | (sx & 7)];

					out[x + k] = p ? (uint8_t) (cb + p) : 0;
				}
			} else {
				for (k = 0; k < run; ++k) {
					unsigned sx = tx + k;
					unsigned p = px[(sx & 8) | (sx & 7)];

					out[x + k] = p ? (uint8_t) (cb + p) : 0;
				}
			}
		}
		x += run;
	}
}

LP_RAMFUNC static void BmpLine(Bmp *b, unsigned y, uint32_t sig)
{
	uint8_t line[W] __attribute__((aligned(4)));

	++lp_sv_stats.bm_lines[b->bg];
	if (sig == SIG_OFF) {
		LP_BitmapFill(b->row0 + y * W, 0, W);
	} else {
		unsigned py = ((sig & 0x3FF) + 1 + y) & b->phm;

		Span(b, py, sig >> 16, line, 0, W);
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

LP_RAMFUNC static void AddCell(Bmp *b, unsigned rel)
{
	unsigned row = SHR_W(b, rel);

	// A cell in a row nothing shows needs no drawing: a line that starts
	// showing it later is drawn whole. (BG3's map area is also OBJ
	// character VRAM, rewritten during play in rows HDMA never shows.)
	if (b->rmask_gen != b->gen + 1) {
		unsigned y, d;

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
					for (j = 0; j < run; ++j) {
						uint8_t *s = b->mapsh + 2 * (rel + j);
						const uint8_t *v = vp + 2 * (i + j);

						if (s[0] != v[0] || s[1] != v[1]) {
							DBG("f%lu bg%u map rel %03X %02X%02X->%02X%02X\n", um_frame, b->bg, rel + j, s[1],
							    s[0], v[1], v[0]);
							s[0] = v[0];
							s[1] = v[1];
							AddCell(b, rel + j);
						}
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
		for (k = 0; k < nwords; ++k) {
			unsigned w = b->mapsh[2 * k] | (b->mapsh[2 * k + 1] << 8);
			unsigned t = (w & 0x3FF) + b->chr;
			unsigned n = b->tsh == 4 ? 4 : 1, j;
			static const uint8_t add[4] = { 0, 1, 16, 17 };

			for (j = 0; j < n; ++j) {
				unsigned tt = (t + add[j]) & b->tmask;

				if (chg[tt >> 3] & bit8[tt & 7]) {
					AddCell(b, k);
					break;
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

		for (i = 0; i < b->ncells; ++i) {
			unsigned r = SHR_W(b, (unsigned) b->cells[i]) & 63;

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
			for (i = 0; i < b->ncells; ++i) {
				unsigned rel = b->cells[i], xs, x1;

				if (SHR_W(b, rel) != row)
					continue;
				xs = (SHL_T(b, rel & (b->mapw - 1)) - h) & b->pwm;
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
				LP_BitmapPut(b->row0 + y * W + lo, line + lo, hi - lo);
			}
		}
		if (b->strip_valid) {
			unsigned d;

			for (d = 0; d < STRIP_ROWS; ++d) {
				unsigned pr = (b->s0 + d) & b->phm, row = SHR_T(b, pr) & 63, lo = W, hi = 0;

				if (!(rows[row >> 5] & bit32[row & 31]))
					continue;
				for (i = 0; i < b->ncells; ++i) {
					unsigned rel = b->cells[i], x0, x1;

					if (SHR_W(b, rel) != row)
						continue;
					x0 = SHL_T(b, rel & (b->mapw - 1));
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
	for (y = 0; y < H; ++y) {
		uint32_t s = b->sig[y];

		if (cur[y] == SIG_OFF) {
			if (s != SIG_OFF)
				BmpLine(b, y, SIG_OFF);
		} else if (cur[y] != s) {
			if (y < y0)
				y0 = y;
			y1 = y + 1;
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

static void ObjHideAll(void)
{
	unsigned i;

	for (i = 0; i < 128; ++i)
		oam_prev[i] = LP_OAM_HIDDEN;
	LP_OamHideAll();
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
		unsigned p = dpage[k];

		for (i = 0; i < 8; ++i) {
			unsigned t = p * 8 + i, j;
			static const uint16_t back[4] = { 0, 1, 16, 17 };

			if (o8[t]) {
				unsigned v = o8[t] & 0x7FFF;

				ObjCopy(t, QuadCell(v >> 2, v & 3));
			}
			for (j = 0; j < 4; ++j) {
				unsigned o = (t - back[j]) & 0x7FF;

				if (o16[o])
					ObjCopy(t, QuadCell((o16[o] & 0x7FFF) >> 2, j));
			}
		}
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
	unsigned first, k, e, i, s;
	uint8_t obsel = um_ppu.reg[0x01];
	unsigned base = (unsigned) (obsel & 7) << 13;
	unsigned ofs2 = ((unsigned) ((obsel >> 3) & 3) + 1) << 13;
	unsigned nmax = sizes[(obsel >> 5) & 7][1];

	++obj_frame;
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
	for (k = 0; k < 128; ++k) {
		unsigned idx = (first + k) & 127;
		const uint8_t *o = um_ppu.oam + idx * 4;
		unsigned hib;

		// Hidden (the game parks sprites at Y = $E0): below the screen
		// whatever the size.
		if (o[1] >= H && o[1] + nmax <= 256)
			continue;
		hib = (um_ppu.oam[0x200 + idx / 4] >> ((idx & 3) * 2)) & 3;
		unsigned sx = o[0] | ((hib & 1) << 8);
		unsigned sy = o[1];
		unsigned attr = o[3];
		unsigned tile = o[2] | ((attr & 1) << 8);
		unsigned n = sizes[(obsel >> 5) & 7][(hib >> 1) & 1];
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
		if (s == npal[eng]) {
			if (npal[eng] < 4) {
				pals[eng][npal[eng]++] = (uint8_t) pal;
			} else {
				s = 0;
				++lp_sv_stats.obj_pal;
			}
		}
		ent[eng][cnt[eng]++] = LP_OAM_ENTRY(sx, y9, n == 16 ? LP_OBJ_16X16 : LP_OBJ_8X8, s, (attr >> 6) & 1,
		                                    (attr >> 7) & 1, (unsigned) cell);
	}
	for (e = 0; e < 2; ++e)
		for (s = npal[e]; s < 4; ++s)
			pals[e][s] = 0;
	LP_ObjConfig(cnt[1], OBJ_WIN, OBJ_WIN);
	LP_ObjSubpal(0, 8u + pals[0][0], 8u + pals[0][1], 8u + pals[0][2], 8u + pals[0][3]);
	LP_ObjSubpal(1, 8u + pals[1][0], 8u + pals[1][1], 8u + pals[1][2], 8u + pals[1][3]);
	VPROF(9);
	for (i = 0; i < 128; ++i) {
		uint32_t v = i < cnt[1] ? ent[1][i] : i < cnt[1] + cnt[0] ? ent[0][i - cnt[1]] : LP_OAM_HIDDEN;

		if (v != oam_prev[i]) {
			oam_prev[i] = v;
			LP_OamSet(i, v);
		}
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
	LinesForget();
	was_blank = 1;
}

LP_RAMFUNC void LP_SnesVideoFrame(void)
{
	uint8_t r0 = um_ppu.reg[0x00];
	unsigned layers;
	int full;

	(void) lp_snesvid_water;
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
	VPROF(1);
	Lines();
	VPROF(3);
	Bg1Frame(full);
	VPROF(4);
	BmpFrame(&bmp2, full);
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
