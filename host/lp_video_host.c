// Umihara Kawase for the Casio Loopy
// Copyright (C) 2026 Derek Quenneville
// SPDX-License-Identifier: GPL-2.0-or-later
//
// Host model of the Loopy video backend, for `umhost vidcmp`: the subset of
// platform/lp_video.h that platform/lp_snesvid.c uses, staged and published
// the way lp_video.c does, over a software Loopy VDP that composes the
// layers as LoopyMSE does (LoopyMSE src/video/render.cpp: draw_bg,
// draw_bitmap, draw_obj, draw_layers, draw_screen_overlay,
// draw_color_math). LoopyMSE draws every sprite (no per-line budget), and so
// does this model.

#include <string.h>

#include "lp_video.h"
#include "lp_video_host.h"

typedef struct {
	uint16_t sx, sy, px, py, w, h;
} BmReg;

typedef struct {
	uint8_t tile[0x10000];
	uint8_t bitmap[0x20000];
	uint16_t palette[256];
	uint32_t oam[128];
	uint16_t bg_ctrl, bg_scroll[4], bg_subpal[2];
	uint16_t obj_ctrl, obj_subpal[2], charbase;
	uint16_t bm_ctrl, bm_subpal;
	BmReg bm[4];
	uint16_t blend, layer, prio, backdrop[2];
} Vdp;

static Vdp live;

// staged
static uint16_t s_pal[256];
static uint16_t s_map[2][LP_BG_ROWS][LP_BG_COLS];
static uint32_t s_oam[128];
static uint16_t s_scroll[4], s_bgsub[2], s_objctrl, s_objsub[2];
static BmReg s_bm[4];
static uint16_t s_blend, s_layer, s_prio, s_backdrop;
#define TQ 256000
static uint8_t tq_data[TQ];
static unsigned tq_off[16384], tq_len[16384], tq_n, tq_used;

// Char uploads a presented frame stages, against the cartridge's queue
// (platform/lp_video.c): 512 uploads or 16 KB, or with PIPELINE a half of
// that for each of its two frames. Past it the cartridge writes the queue
// to VRAM at once (QueueFull), while the frame before is still on screen.
// This model never does; it counts.
lp_host_tq_stats_t lp_host_tq;
static unsigned long tq_frame_n, tq_frame_bytes;

void LP_PalSet(unsigned idx, uint16_t rgb555) { s_pal[idx & 0xFF] = rgb555; }
uint16_t LP_PalGet(unsigned idx) { return s_pal[idx & 0xFF]; }
void LP_Bg0Cell(unsigned cx, unsigned cy, uint16_t cell) { s_map[0][cy & 31][cx & 63] = cell; }
void LP_Bg1Cell(unsigned cx, unsigned cy, uint16_t cell) { s_map[1][cy & 31][cx & 63] = cell; }
void LP_Bg0Scroll(uint16_t x, uint16_t y) { s_scroll[0] = x; s_scroll[1] = y; }
void LP_Bg1Scroll(uint16_t x, uint16_t y) { s_scroll[2] = x; s_scroll[3] = y; }
void LP_OamSet(unsigned slot, uint32_t entry) { s_oam[slot & 127] = entry; }
void LP_OamHide(unsigned slot) { s_oam[slot & 127] = LP_OAM_HIDDEN; }

void LP_OamHideAll(void)
{
	unsigned i;

	for (i = 0; i < 128; ++i)
		s_oam[i] = LP_OAM_HIDDEN;
}

void LP_ObjConfig(unsigned split, unsigned win0, unsigned win1)
{
	s_objctrl = (uint16_t) (((win0 & 7) << 11) | ((win1 & 7) << 8) | (split & 0xFF));
}

void LP_ModelMemory(const uint8_t **tile, const uint8_t **bitmap, const uint16_t **pal, const uint32_t **oam)
{
	*tile = live.tile;
	*bitmap = live.bitmap;
	*pal = live.palette;
	*oam = live.oam;
}

void LP_ModelRegs(uint16_t *r)
{
	unsigned n = 0, i;

	r[n++] = live.bg_ctrl;
	for (i = 0; i < 4; ++i)
		r[n++] = live.bg_scroll[i];
	r[n++] = live.bg_subpal[0];
	r[n++] = live.bg_subpal[1];
	r[n++] = live.obj_ctrl;
	r[n++] = live.obj_subpal[0];
	r[n++] = live.obj_subpal[1];
	r[n++] = live.charbase;
	r[n++] = live.blend;
	r[n++] = live.layer;
	r[n++] = live.prio;
	r[n++] = live.backdrop[0];
	r[n++] = live.backdrop[1];
	r[n++] = live.bm_ctrl;
	r[n++] = live.bm_subpal;
	for (i = 0; i < 4; ++i) {
		r[n++] = live.bm[i].sx;
		r[n++] = live.bm[i].sy;
		r[n++] = live.bm[i].px;
		r[n++] = live.bm[i].py;
		r[n++] = live.bm[i].w;
		r[n++] = live.bm[i].h;
	}
}

void LP_VideoObjState(uint32_t *oam, uint16_t *cs)
{
	memcpy(oam, s_oam, sizeof s_oam);
	cs[0] = s_objctrl;
	cs[1] = s_objsub[0];
	cs[2] = s_objsub[1];
}

void LP_ObjSubpal(unsigned engine, unsigned s0, unsigned s1, unsigned s2, unsigned s3)
{
	s_objsub[engine & 1] = (uint16_t) ((s0 & 15) | ((s1 & 15) << 4) | ((s2 & 15) << 8) | ((s3 & 15) << 12));
}

void LP_BgSubpal(unsigned layer, unsigned s0, unsigned s1, unsigned s2, unsigned s3)
{
	s_bgsub[layer & 1] = (uint16_t) ((s0 & 15) | ((s1 & 15) << 4) | ((s2 & 15) << 8) | ((s3 & 15) << 12));
}

void LP_VideoSnesMode(void)
{
	memset(&live, 0, sizeof live);
	live.bg_ctrl = 0x0A;    // split 64x32, BG0 8bpp, 8 px tiles
	live.bm_ctrl = 0;       // 8bpp, two 256x256 halves
	live.blend = 4;
	LP_OamHideAll();
	memcpy(live.oam, s_oam, sizeof s_oam);
}

void LP_VideoDisplay(uint16_t layer_ctrl, uint16_t screenprio, uint16_t blend)
{
	s_layer = layer_ctrl;
	s_prio = screenprio;
	s_blend = blend;
}

void LP_BackdropA(uint16_t rgb555) { s_backdrop = rgb555; }

void LP_BmLayer(unsigned bm, uint16_t scrollx, uint16_t scrolly, uint16_t screenx, uint16_t screeny,
                uint16_t width, uint16_t height)
{
	BmReg *r = &s_bm[bm & 3];

	r->sx = scrollx;
	r->sy = scrolly;
	r->px = screenx;
	r->py = screeny;
	r->w = width;
	r->h = height;
}

void LP_TileFlush(void)
{
	unsigned e, used = 0;

	for (e = 0; e < tq_n; ++e) {
		unsigned i;

		for (i = 0; i < tq_len[e]; ++i)
			live.tile[(8192u + tq_off[e] + i) & 0xFFFF] = tq_data[used + i];
		used += tq_len[e];
	}
	tq_n = tq_used = 0;
}

void LP_TileQueue(unsigned off, const uint8_t *src, unsigned n)
{
	n &= ~1u;
	++tq_frame_n;
	tq_frame_bytes += n;
	if (tq_n == 16384 || tq_used + n > TQ)
		LP_TileFlush();
	memcpy(tq_data + tq_used, src, n);
	tq_off[tq_n] = off;
	tq_len[tq_n] = n;
	++tq_n;
	tq_used += n;
}

void LP_BitmapPut(unsigned off, const uint8_t *src, unsigned n)
{
	memcpy(live.bitmap + (off & 0x1FFFF), src, n);
}

void LP_BitmapFill(unsigned off, uint8_t v, unsigned n)
{
	memset(live.bitmap + (off & 0x1FFFF), v, n);
}

void LP_VideoPresent(void)
{
	unsigned b, r, c;

	if (tq_frame_n > lp_host_tq.max_n)
		lp_host_tq.max_n = tq_frame_n;
	if (tq_frame_bytes > lp_host_tq.max_bytes)
		lp_host_tq.max_bytes = tq_frame_bytes;
	if (tq_frame_n > 256 || tq_frame_bytes > 8192) {
		if (!lp_host_tq.over_half)
			lp_host_tq.first_over_half = lp_host_tq.presents;
		if (lp_host_tq.over_half < 64)
			lp_host_tq.over_at[lp_host_tq.over_half] = lp_host_tq.presents;
		++lp_host_tq.over_half;
	}
	if (tq_frame_n > 512 || tq_frame_bytes > 16384)
		++lp_host_tq.over_whole;
	++lp_host_tq.presents;
	tq_frame_n = tq_frame_bytes = 0;
	LP_TileFlush();
	for (b = 0; b < 4; ++b)
		live.bm[b] = s_bm[b];
	live.blend = s_blend;
	live.layer = s_layer;
	live.prio = s_prio;
	live.backdrop[0] = s_backdrop;
	memcpy(live.bg_scroll, s_scroll, sizeof s_scroll);
	for (b = 0; b < 2; ++b)
		for (r = 0; r < LP_BG_ROWS; ++r)
			for (c = 0; c < LP_BG_COLS; ++c) {
				unsigned o = (b ? 4096u : 0u) + (r * 64u + c) * 2u;

				live.tile[o] = (uint8_t) (s_map[b][r][c] >> 8);
				live.tile[o + 1] = (uint8_t) s_map[b][r][c];
			}
	memcpy(live.palette, s_pal, sizeof s_pal);
	live.obj_ctrl = s_objctrl;
	memcpy(live.obj_subpal, s_objsub, sizeof s_objsub);
	memcpy(live.bg_subpal, s_bgsub, sizeof s_bgsub);
	memcpy(live.oam, s_oam, sizeof s_oam);
}

// --- the VDP's picture (render.cpp) ---------------------------------------------

static uint8_t scr[2][256];

static void WriteScreen(int s, int x, uint8_t v)
{
	x &= 0x1FF;
	if (x < 256)
		scr[s][x] = v;
}

static void GetMap(int *w, int *h, unsigned *bg1_start, unsigned *data_start)
{
	switch ((live.bg_ctrl >> 1) & 3) {
	case 0: *w = 64; *h = 64; break;
	case 1: *w = 64; *h = 32; break;
	case 2: *w = 32; *h = 64; break;
	default: *w = 32; *h = 32; break;
	}
	*data_start = (unsigned) (*w * *h) << 1;
	if (live.bg_ctrl & 1) {
		*bg1_start = 0;
	} else {
		*bg1_start = *data_start;
		*data_start <<= 1;
	}
}

static void DrawBg(int index, int sy)
{
	int mw, mh, sx;
	unsigned bg1s, ds;
	int is8 = index == 0 && (live.bg_ctrl & 8);
	int ts = 8 << ((live.bg_ctrl >> (index == 0 ? 6 : 4)) & 3);
	unsigned map_start;

	if (!(live.layer & (1u << index)))
		return;
	GetMap(&mw, &mh, &bg1s, &ds);
	map_start = index == 1 ? bg1s : 0;
	for (sx = 0; sx < 256; ++sx) {
		int x = (sx + live.bg_scroll[index * 2]) & (mw * ts - 1);
		int y = (sy + live.bg_scroll[index * 2 + 1]) & (mh * ts - 1);
		unsigned mo = (unsigned) (x / ts + (y / ts) * mw);
		uint16_t d = (uint16_t) ((live.tile[(map_start + (mo << 1)) & 0xFFFF] << 8) |
		                         live.tile[(map_start + (mo << 1) + 1) & 0xFFFF]);
		unsigned ti = d & 0x7FF;
		int screen = (d >> 11) & 1, pd = (d >> 12) & 3;
		int tx = x & (ts - 1), ty = y & (ts - 1);
		unsigned offs;
		uint8_t td;

		if ((d >> 14) & 1) tx = ts - 1 - tx;
		if (d >> 15) ty = ts - 1 - ty;
		ti += (unsigned) (ty & ~7);
		ti += (unsigned) (tx >> 3);
		offs = (unsigned) (tx & 7) + (unsigned) ((ty & 7) * 8) + (ti << 6);
		if (is8) {
			td = live.tile[(ds + offs) & 0xFFFF];
		} else {
			offs >>= 1;
			offs += (unsigned) live.charbase << 9;
			td = live.tile[(ds + offs) & 0xFFFF];
			td = (tx & 1) ? (td & 15) : (td >> 4);
		}
		if (!td)
			continue;
		if (!is8)
			td |= (uint8_t) (((live.bg_subpal[index] >> (pd * 4)) & 15) << 4);
		WriteScreen(screen, sx, td);
	}
}

static void DrawBitmap(int index, int y)
{
	BmReg *r = &live.bm[index];
	int screenx, vl, vr, is8 = 0, splitx = 0, splity = 0, vw = 0, vh = 0, x, end, mode;
	int data_y;
	uint8_t line[256];
	uint8_t subbits;

	if (!(live.layer & (4u << index)))
		return;
	if (((y - r->py) & 0x1FF) > (r->h & 0xFF))
		return;
	screenx = r->px & 0x1FF;
	if (screenx & 0x100)
		screenx -= 0x200;
	vl = screenx + ((r->w >> 8) & 0xFF);
	if (vl < 0) vl = 0;
	vr = screenx + (r->w & 0xFF);
	if (vr > 255) vr = 255;
	if (vl > 255 || vr < 0)
		return;
	switch (live.bm_ctrl) {
	case 0: is8 = 1; splity = 1; vw = 256; vh = 256; break;
	case 1: is8 = 1; vw = 256; vh = 512; break;
	case 2: splity = 1; vw = 512; vh = 256; break;
	case 3: splitx = 1; vw = 256; vh = 512; break;
	default: vw = 512; vh = 512; break;
	}
	subbits = (uint8_t) (((live.bm_subpal >> ((3 - index) * 4)) & 15) << 4);
	data_y = (y + (r->sy & 0x1FF) - (r->py & 0x1FF)) & (vh - 1);
	if (splity)
		data_y |= r->sy & 0x100;
	end = (r->w & 0xFF) + 1 > 255 ? 255 : (r->w & 0xFF) + 1;
	for (x = 0; x <= end; ++x) {
		int dx = (x + (r->sx & 0x1FF)) & (vw - 1);
		uint8_t d;

		if (splitx)
			dx |= r->sx & 0x100;
		if (is8) {
			d = live.bitmap[(unsigned) (dx + data_y * 256) & 0x1FFFF];
		} else {
			d = live.bitmap[(unsigned) ((dx >> 1) + data_y * 256) & 0x1FFFF];
			d = (dx & 1) ? (d & 15) : (d >> 4);
			if (d)
				d |= subbits;
		}
		line[x] = d;
	}
	mode = (live.layer >> (8 + 2 * (index >> 1))) & 3;
	for (x = vl; x <= vr; ++x) {
		uint8_t d = line[(x - screenx) & 0xFF];

		if (!d)
			continue;
		if (mode & 1)
			WriteScreen(1, x, d);
		if (mode & 2)
			WriteScreen(0, x, d);
	}
}

static void DrawObj(int index, int sy)
{
	int mw, mh, id;
	unsigned bg1s, ds;

	if (!(live.layer & (0x40u << index)))
		return;
	GetMap(&mw, &mh, &bg1s, &ds);
	for (id = 127; id >= 0; --id) {
		int test = (id - (live.obj_ctrl & 0xFF)) & 0xFF;
		uint32_t d = live.oam[id];
		int size = (d >> 10) & 3, ow, oh, st, en, sx0, sx, mode;

		if (index == 0 && test >= 128)
			continue;
		if (index == 1 && test < 128)
			continue;
		ow = size == 0 ? 8 : size == 3 ? 32 : 16;
		oh = size == 0 ? 8 : size == 1 ? 16 : 32;
		st = (int) ((d >> 16) & 0xFF) | (int) (((d >> 9) & 1) << 8);
		en = (st + oh) & 0x1FF;
		if (en > st) {
			if (sy < st || sy >= en)
				continue;
		} else {
			if (sy < st && sy >= en)
				continue;
		}
		sx0 = (int) (d & 0x1FF);
		mode = (live.layer >> (12 + 2 * index)) & 3;
		for (sx = sx0; sx < sx0 + ow; ++sx) {
			int tx, ty;
			unsigned ti, offs;
			uint8_t td;

			if ((sx & 0x1FF) >= 256)
				continue;
			tx = (sx - sx0) & (ow - 1);
			if ((d >> 14) & 1) tx = ow - 1 - tx;
			ty = (sy - st) & (oh - 1);
			if ((d >> 15) & 1) ty = oh - 1 - ty;
			ti = d >> 24;
			ti += (unsigned) (ty & ~7);
			ti += (unsigned) (tx >> 3);
			ti += (unsigned) (((live.obj_ctrl >> (index == 0 ? 11 : 8)) & 7) << 8);
			offs = (unsigned) (tx & 7) + (unsigned) ((ty & 7) * 8) + (ti << 6);
			offs >>= 1;
			offs += (unsigned) live.charbase << 9;
			td = live.tile[(ds + offs) & 0xFFFF];
			td = (tx & 1) ? (td & 15) : (td >> 4);
			if (!td)
				continue;
			td |= (uint8_t) (((live.obj_subpal[index] >> (((d >> 12) & 3) * 4)) & 15) << 4);
			if (mode & 1)
				WriteScreen(1, sx, td);
			if (mode & 2)
				WriteScreen(0, sx, td);
		}
	}
}

void LP_ModelRender(uint16_t *out)
{
	int y, x;

	for (y = 0; y < 224; ++y) {
		int bmprio = live.prio & 1, bg0prio = (live.prio >> 1) & 1, obj0prio = (live.prio >> 2) & 3;
		int low = bmprio == 1 ? 0 : 2, hi = (low + 2) & 3;

		memset(scr, 0, sizeof scr);
		if (obj0prio == 3) DrawObj(0, y);
		DrawBg(1, y);
		if (!bg0prio) DrawBg(0, y);
		if (obj0prio == 2) DrawObj(0, y);
		DrawBitmap(low + 1, y);
		DrawBitmap(low, y);
		if (obj0prio == 1) DrawObj(0, y);
		DrawBitmap(hi + 1, y);
		DrawBitmap(hi, y);
		if (bg0prio) DrawBg(0, y);
		DrawObj(1, y);
		if (obj0prio == 0) DrawObj(0, y);
		for (x = 0; x < 256; ++x) {
			uint16_t a = (live.prio & 0x40) ? (scr[0][x] ? live.palette[scr[0][x]] : live.backdrop[0]) : 0;
			uint16_t b = (live.prio & 0x20) ? ((scr[1][x] && !(live.prio & 0x10)) ? live.palette[scr[1][x]] : live.backdrop[1]) : 0;
			uint16_t o;

			switch (live.blend & 7) {
			case 4: o = scr[1][x] ? b : a; break;
			case 5: o = scr[0][x] ? a : b; break;
			default: {
				int ar = (a >> 10) & 31, ag = (a >> 5) & 31, ab = a & 31;
				int br = (b >> 10) & 31, bgc = (b >> 5) & 31, bb = b & 31;
				int rr, gg, bl;

				if (live.prio & 0x80) { rr = ar - br; gg = ag - bgc; bl = ab - bb; }
				else { rr = ar + br; gg = ag + bgc; bl = ab + bb; }
				if ((live.blend & 7) == 1) { rr >>= 1; gg >>= 1; bl >>= 1; }
				rr = rr < 0 ? 0 : rr > 31 ? 31 : rr;
				gg = gg < 0 ? 0 : gg > 31 ? 31 : gg;
				bl = bl < 0 ? 0 : bl > 31 ? 31 : bl;
				o = (uint16_t) ((rr << 10) | (gg << 5) | bl);
				break;
			}
			}
			out[y * 256 + x] = o;
		}
	}
}
