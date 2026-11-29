// Umihara Kawase for the Casio Loopy
// Copyright (C) 2026 Derek Quenneville
// SPDX-License-Identifier: GPL-2.0-or-later
//
// Reference renderer (see ppu_render.h). The layer arithmetic follows the
// model docs/video-design.md verified against Mesen (tools/video_layers.py):
// BG rows at V + 1 + y, sprites at their OAM Y, mode 1 order with the BG3
// priority bit, HDMA evaluated from the channel registers at frame start.

#include <string.h>

#include "snes/bus.h"
#include "snes/io.h"
#include "snes/ppu_render.h"

#define W UM_SCREEN_W
#define H UM_SCREEN_H

static uint16_t Word(uint32_t w)
{
	return (uint16_t) (um_ppu.vram[(2u * w) & 0xFFFFu] | (um_ppu.vram[(2u * w + 1u) & 0xFFFFu] << 8));
}

static unsigned Px4(unsigned t, unsigned x, unsigned y)
{
	uint32_t o = (t * 32u) & 0xFFFFu;
	unsigned b = 7 - x;
	uint8_t *v = um_ppu.vram;

	return ((v[(o + 2 * y) & 0xFFFF] >> b) & 1u) | (((v[(o + 2 * y + 1) & 0xFFFF] >> b) & 1u) << 1) |
	       (((v[(o + 16 + 2 * y) & 0xFFFF] >> b) & 1u) << 2) | (((v[(o + 16 + 2 * y + 1) & 0xFFFF] >> b) & 1u) << 3);
}

static unsigned Px2(unsigned t, unsigned x, unsigned y)
{
	uint32_t o = (t * 16u) & 0xFFFFu;
	unsigned b = 7 - x;
	uint8_t *v = um_ppu.vram;

	return ((v[(o + 2 * y) & 0xFFFF] >> b) & 1u) | (((v[(o + 2 * y + 1) & 0xFFFF] >> b) & 1u) << 1);
}

// --- HDMA ------------------------------------------------------------------

static void HdmaWrite(um_lines_t *l, unsigned line, uint8_t reg, const uint8_t *data, unsigned mode)
{
	unsigned n;

	for (n = line; n < H; ++n) {
		switch (reg) {
		case 0x2C: l->main[n] = data[0]; break;
		case 0x2D: l->sub[n] = data[0]; break;
		case 0x00: l->bright[n] = data[0]; break;
		case 0x0D: case 0x0F: case 0x11: case 0x13: {
			unsigned bg = (unsigned) (reg - 0x0D) / 2;

			if (mode == 2 || mode == 3) {
				l->hofs[bg][n] = (uint16_t) ((data[0] | (data[1] << 8)) & 0x3FF);
				if (mode == 3)
					l->vofs[bg][n] = (uint16_t) ((data[2] | (data[3] << 8)) & 0x3FF);
			}
			break;
		}
		case 0x0E: case 0x10: case 0x12: case 0x14: {
			unsigned bg = (unsigned) (reg - 0x0E) / 2;

			if (mode == 2)
				l->vofs[bg][n] = (uint16_t) ((data[0] | (data[1] << 8)) & 0x3FF);
			break;
		}
		default:
			break;
		}
	}
}

void um_ppu_lines(um_lines_t *l)
{
	static const uint8_t len[8] = { 1, 2, 2, 4, 4, 4, 2, 4 };
	unsigned ch, y, bg;

	for (y = 0; y < H; ++y) {
		l->main[y] = um_ppu.reg[0x2C];
		l->sub[y] = um_ppu.reg[0x2D];
		l->bright[y] = um_ppu.reg[0x00];
		for (bg = 0; bg < 4; ++bg) {
			l->hofs[bg][y] = um_ppu.scroll[bg * 2];
			l->vofs[bg][y] = um_ppu.scroll[bg * 2 + 1];
		}
	}
	for (ch = 0; ch < 8; ++ch) {
		const uint8_t *c = um_io.dma[ch];
		uint32_t ptr;
		unsigned line = 0, mode;
		uint8_t reg;

		if (!(um_io.hdmaen & (1u << ch)))
			continue;
		if (c[0] & 0x40)
			continue;    // indirect tables: not used by this game
		mode = c[0] & 7;
		reg = c[1];
		ptr = ((uint32_t) c[4] << 16) | ((uint32_t) c[3] << 8) | c[2];
		while (line < H) {
			uint8_t count = um_rd8(ptr);
			unsigned n, k;
			uint8_t data[4];

			if (count == 0)
				break;
			ptr = (ptr & 0xFF0000) | ((ptr + 1) & 0xFFFF);
			n = count & 0x7F;
			if (count & 0x80) {
				if (n == 0)
					n = 128;
				for (k = 0; k < n && line < H; ++k, ++line) {
					unsigned b;

					for (b = 0; b < len[mode]; ++b) {
						data[b] = um_rd8(ptr);
						ptr = (ptr & 0xFF0000) | ((ptr + 1) & 0xFFFF);
					}
					HdmaWrite(l, line, reg, data, mode);
				}
			} else {
				unsigned b;

				for (b = 0; b < len[mode]; ++b) {
					data[b] = um_rd8(ptr);
					ptr = (ptr & 0xFF0000) | ((ptr + 1) & 0xFFFF);
				}
				HdmaWrite(l, line, reg, data, mode);
				line += n;
			}
		}
	}
	// The V-IRQ (80:8433) writes $0BC0 to $2100 at the line $4209/$420A
	// names (80:8453), while $4200 enables it.
	if (um_io.nmitimen & 0x20) {
		unsigned v = (unsigned) (um_io.htime_vtime[2] | (um_io.htime_vtime[3] << 8)) & 0x1FF;

		for (y = v; y < H; ++y)
			l->bright[y] = um_wram[0x0BC0];
	}
}

// --- layers ------------------------------------------------------------------

#define NONE 0xFFFF

static uint16_t layer[9][H * W];   // colour index + 1, or 0 when clear

static void DrawBG(unsigned bg, const um_lines_t *l, uint16_t *lo, uint16_t *hi)
{
	uint8_t sc = um_ppu.reg[0x07 + bg];
	unsigned base = (unsigned) (sc >> 2) << 10;          // map base, words
	unsigned wshift = (sc & 1) ? 6 : 5;
	unsigned wmask = (sc & 1) ? 63 : 31;
	unsigned hmask = (sc & 2) ? 63 : 31;
	unsigned chr = bg < 2 ? (unsigned) ((um_ppu.reg[0x0B] >> (4 * bg)) & 0x0F) << 12
	                      : (unsigned) ((um_ppu.reg[0x0C] >> (4 * (bg - 2))) & 0x0F) << 12;
	unsigned big = (um_ppu.reg[0x05] >> (4 + bg)) & 1;   // 16x16 characters (docs/video-design.md sec. 3)
	unsigned tsh = big ? 4 : 3, tmask = big ? 15 : 7;
	unsigned bpp2 = (bg == 2);
	unsigned x, y;

	for (y = 0; y < H; ++y) {
		unsigned sx = l->hofs[bg][y], sy = l->vofs[bg][y];
		unsigned my = (sy + 1 + y) & ((hmask + 1) * (tmask + 1) - 1);

		for (x = 0; x < W; ++x) {
			unsigned mx = (sx + x) & ((wmask + 1) * (tmask + 1) - 1);
			uint16_t wd;
			unsigned tx, ty, t, p, pal;

			if (bg == 0 && (sc & 1) && !(sc & 2)) {
				// BG1's 64x32 map as this game's writer lays it out and
				// Mesen shows it (docs/video-design.md sec. 2).
				unsigned c = mx >> 3;

				wd = Word(base + (c >= 32 ? 0x400u : 0u) + ((my >> 3) & 31) * 32u + (c & 31));
			} else {
				wd = Word(base + ((my >> tsh) << wshift) + (mx >> tsh));
			}
			tx = mx & tmask;
			ty = my & tmask;
			if (wd & 0x4000) tx = tmask - tx;
			if (wd & 0x8000) ty = tmask - ty;
			t = (wd & 0x3FF);
			if (big)
				t = t + (tx >> 3) + 16 * (ty >> 3);
			// The character base is in words: a 2bpp tile is 8 words, a
			// 4bpp tile 16.
			if (bpp2) {
				p = Px2(t + (chr >> 3), tx & 7, ty & 7);
				pal = (wd >> 10) & 7;
				if (p)
					((wd & 0x2000) ? hi : lo)[y * W + x] = (uint16_t) (pal * 4 + p + 1);
			} else {
				p = Px4(t + (chr >> 4), tx & 7, ty & 7);
				pal = (wd >> 10) & 7;
				if (p)
					((wd & 0x2000) ? hi : lo)[y * W + x] = (uint16_t) (pal * 16 + p + 1);
			}
		}
	}
}

int um_ppu_obj_rotation = 1;

static void DrawOBJ(uint16_t *by_prio[4])
{
	unsigned first = (um_ppu_obj_rotation && (um_ppu.reg[0x03] & 0x80)) ?
	                 ((unsigned) (um_ppu.oam_reload >> 1) & 0x7F) : 0;
	int k;

	// Front to back is first, first+1, ...; draw back to front.
	for (k = 127; k >= 0; --k) {
		unsigned i = (first + (unsigned) k) & 127;
		const uint8_t *e = um_ppu.oam + i * 4;
		uint8_t hib = (uint8_t) ((um_ppu.oam[0x200 + i / 4] >> ((i & 3) * 2)) & 3);
		int sx = e[0] | ((hib & 1) << 8);
		unsigned sy = e[1];
		unsigned attr = e[3];
		unsigned tile = e[2] | ((attr & 1) << 8);
		unsigned n = (hib & 2) ? 16 : 8;
		unsigned pal = (attr >> 1) & 7, prio = (attr >> 4) & 3;
		unsigned kx, ky;

		if (sx >= 256)
			sx -= 512;
		for (ky = 0; ky < n; ++ky) {
			unsigned yy = (sy + ky) & 0xFF;

			if (yy >= H)
				continue;
			for (kx = 0; kx < n; ++kx) {
				int xx = sx + (int) kx;
				unsigned tx, ty, p;

				if (xx < 0 || xx >= W)
					continue;
				tx = (attr & 0x40) ? n - 1 - kx : kx;
				ty = (attr & 0x80) ? n - 1 - ky : ky;
				p = Px4(tile + (tx >> 3) + 16 * (ty >> 3), tx & 7, ty & 7);
				if (p)
					by_prio[prio][yy * W + (unsigned) xx] = (uint16_t) (0x80 + pal * 16 + p + 1);
			}
		}
	}
}

// The layers DrawBG and DrawOBJ fill, in the order Top() indexes them.
enum { L_BG1LO, L_BG1HI, L_BG2LO, L_BG2HI, L_BG3LO, L_BG3HI, L_OBJ0, L_OBJ1, L_OBJ2, L_OBJ3, L_N };

// The front pixel of one screen (main or sub) at i for the layer mask m:
// colour index + 1, 0 for the backdrop; *src is the layer it came from
// (0-2 BG1-3, 4 OBJ, 5 the backdrop): mode 1 front to back, and with the
// BG3 priority bit BG3's high cells first.
static uint16_t Top(uint16_t *const *L, unsigned i, unsigned m, int bg3prio, unsigned *src)
{
	uint16_t v = 0;
	unsigned s = 5;

#define TAKE(k, en, from) do { if (!v && (en) && L[k][i]) { v = L[k][i]; s = (from); } } while (0)
	if (bg3prio) TAKE(L_BG3HI, m & 4, 2);
	TAKE(L_OBJ3, m & 16, 4);
	TAKE(L_BG1HI, m & 1, 0);
	TAKE(L_BG2HI, m & 2, 1);
	TAKE(L_OBJ2, m & 16, 4);
	TAKE(L_BG1LO, m & 1, 0);
	TAKE(L_BG2LO, m & 2, 1);
	TAKE(L_OBJ1, m & 16, 4);
	if (!bg3prio) TAKE(L_BG3HI, m & 4, 2);
	TAKE(L_OBJ0, m & 16, 4);
	TAKE(L_BG3LO, m & 4, 2);
#undef TAKE
	*src = s;
	return v;
}

static uint16_t Cg(uint16_t v)
{
	unsigned k = v ? v - 1u : 0u;

	return (uint16_t) (um_ppu.cgram[2 * k] | (um_ppu.cgram[2 * k + 1] << 8));
}

// Colour math ($2130 CGWSEL, $2131 CGADSUB, $2132 the fixed colour), for
// the main-screen pixel c from layer src with colour index + 1 v. The
// game uses it on one screen (82:DC3A: OBJ on the sub screen added to
// BG2, $2130 = $02, $2131 = $02); windows are not modelled, so math runs
// only where CGWSEL says "always" (bits 4-5 clear), and clipping to black
// only where it says "always" (bits 6-7 set).
static uint16_t Math(uint16_t c, unsigned src, uint16_t v, uint16_t *const *L, unsigned i,
                     unsigned sub, int bg3prio)
{
	uint8_t cgwsel = um_ppu.reg[0x30], cgadsub = um_ppu.reg[0x31];
	uint16_t fixed = (uint16_t) (um_ppu.coldata[0] | (um_ppu.coldata[1] << 5) | (um_ppu.coldata[2] << 10));
	uint16_t d = fixed;
	unsigned half = (cgadsub >> 6) & 1, on, k, out = 0;

	if (src < 4)
		on = (cgadsub >> src) & 1;
	else if (src == 4)
		on = ((cgadsub >> 4) & 1) && (v - 1u) >= 0xC0;   // OBJ palettes 4-7 only
	else
		on = (cgadsub >> 5) & 1;
	if ((cgwsel & 0xC0) == 0xC0)
		c = 0;
	if (!on || (cgwsel & 0x30) != 0)
		return c;
	if (cgwsel & 2) {
		unsigned s2;
		uint16_t v2 = Top(L, i, sub, bg3prio, &s2);

		// A sub-screen backdrop is the fixed colour, and is not halved.
		if (v2)
			d = Cg(v2);
		else
			half = 0;
	}
	for (k = 0; k < 15; k += 5) {
		int a = (c >> k) & 31, b = (d >> k) & 31, r;

		r = (cgadsub & 0x80) ? a - b : a + b;
		if (half)
			r >>= 1;
		if (r < 0)
			r = 0;
		if (r > 31)
			r = 31;
		out |= (unsigned) r << k;
	}
	return (uint16_t) out;
}

void um_ppu_render(uint16_t *out)
{
	static um_lines_t l;
	static uint16_t obj3[H * W];
	uint16_t *L[L_N];
	uint16_t *obj[4];
	unsigned x, y;
	int bg3prio = (um_ppu.reg[0x05] & 0x08) != 0;

	for (x = 0; x < 9; ++x)
		L[x] = layer[x];
	L[L_OBJ3] = obj3;
	obj[0] = L[L_OBJ0];
	obj[1] = L[L_OBJ1];
	obj[2] = L[L_OBJ2];
	obj[3] = L[L_OBJ3];
	memset(layer, 0, sizeof layer);
	memset(obj3, 0, sizeof obj3);
	um_ppu_lines(&l);
	DrawBG(0, &l, L[L_BG1LO], L[L_BG1HI]);
	DrawBG(1, &l, L[L_BG2LO], L[L_BG2HI]);
	DrawBG(2, &l, L[L_BG3LO], L[L_BG3HI]);
	DrawOBJ(obj);

	for (y = 0; y < H; ++y) {
		uint8_t m = l.main[y];
		unsigned br = l.bright[y] & 0x0F;
		int blank = (l.bright[y] & 0x80) != 0;

		for (x = 0; x < W; ++x) {
			unsigned i = y * W + x;
			unsigned src;
			uint16_t v = Top(L, i, m, bg3prio, &src);
			uint16_t c;
			unsigned r, g, b;

			c = Math(Cg(v), src, v, L, i, l.sub[y], bg3prio);
			if (blank) {
				out[i] = 0;
				continue;
			}
			r = ((c & 31) * br) / 15;
			g = (((c >> 5) & 31) * br) / 15;
			b = (((c >> 10) & 31) * br) / 15;
			out[i] = (uint16_t) (r | (g << 5) | (b << 10));
		}
	}
}
