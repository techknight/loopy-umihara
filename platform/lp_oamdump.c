// Umihara Kawase for the Casio Loopy
// Copyright (C) 2026 Derek Quenneville
// SPDX-License-Identifier: GPL-2.0-or-later
//
// OAMDUMP=F builds (a debug aid): at game frame F, right after the frame's
// conversion and once the frame before it is on screen, the SNES sprite
// table, the Loopy sprite state staged for F, and what the Loopy's video
// memory holds (frame F-1 as published) go into save RAM, every value
// big-endian:
//
//   +0x0000  "OAM3", then the game frame (um_frame)
//   +0x0008  SNES OAM, 0x220 bytes
//   +0x0228  $2101, $2102, $2103, 0, then the OAM reload address (2 bytes)
//   +0x0230  the Loopy OAM as staged for F, 128 longwords
//   +0x0430  OBJ_CTRL, OBJ_SUBPAL[0], OBJ_SUBPAL[1] as staged
//   +0x0436  F-1's publish (PIPELINE): VCOUNT at its start and end, and the
//            char and bitmap bytes it wrote
//   +0x0440  the Loopy OAM as it is in the VDP, 128 longwords
//   +0x0640  the palette as it is in the VDP, 256 words
//   +0x0840  every tile VRAM cell (2048 of 32 bytes): a 16-bit check sum
//   +0x1840  every line of bitmap 0 (224 of 256 bytes): a 16-bit check sum
//   +0x1A00  the display registers as read back: BG_CTRL, BG_SCROLL[4],
//            BG_SUBPAL[2], OBJ_CTRL, OBJ_SUBPAL[2], CHARBASE, BLEND,
//            LAYER_CTRL, SCREENPRIO, BACKDROP_A, BACKDROP_B, BM_CTRL,
//            BM_SUBPAL, then for bitmaps 0-3 SCROLLX, SCROLLY, SCREENX,
//            SCREENY, WIDTH, HEIGHT (42 words)
//
// Then the cartridge stops there, so that LoopyMSE goes on showing just
// this state: a screenshot taken later shows F-1 as published, with
// nothing written while it is displayed.
// `umhost vidcmp` with VID_OAMDUMP=F writes the same from the host model
// (host/vidcmp.c); tools/oamdump_cmp.py compares the two. A difference in
// the SNES table is the game going another way; one only in the Loopy
// state is the conversion or the video backend; one only in what the VDP
// holds is the publishing.

#ifdef LP_OAMDUMP

#include "loopy.h"

#include "lp_video.h"
#include "snes/io.h"
#include "snes/run.h"

#define DUMP_SRAM ((volatile uint8_t *) 0x02000000)

static void Put8(unsigned at, uint8_t v)
{
	DUMP_SRAM[at] = v;
}

static void Put16(unsigned at, uint16_t v)
{
	Put8(at, (uint8_t) (v >> 8));
	Put8(at + 1u, (uint8_t) v);
}

static void Put32(unsigned at, uint32_t v)
{
	Put16(at, (uint16_t) (v >> 16));
	Put16(at + 2u, (uint16_t) v);
}

// The same sum the host uses (vidcmp.c OdSum): rotate left one, add.
static uint16_t Sum(uint16_t s, uint8_t b)
{
	return (uint16_t) (((s << 1) | (s >> 15)) + b);
}

void LP_OamDump(void)
{
	uint32_t oam[128];
	uint16_t cs[3];
	unsigned i, k;

	if (um_frame != (unsigned long) LP_OAMDUMP)
		return;
#ifdef LP_PIPELINE
	LP_VideoWaitQueued();
#endif
	Put8(0, 'O');
	Put8(1, 'A');
	Put8(2, 'M');
	Put8(3, '3');
	Put32(4, (uint32_t) um_frame);
	for (i = 0; i < 0x220u; ++i)
		Put8(8u + i, um_ppu.oam[i]);
	Put8(0x228u, um_ppu.reg[0x01]);
	Put8(0x229u, um_ppu.reg[0x02]);
	Put8(0x22Au, um_ppu.reg[0x03]);
	Put8(0x22Bu, 0);
	Put16(0x22Cu, um_ppu.oam_reload);
	LP_VideoObjState(oam, cs);
	for (i = 0; i < 128u; ++i)
		Put32(0x230u + 4u * i, oam[i]);
	for (i = 0; i < 3u; ++i)
		Put16(0x430u + 2u * i, cs[i]);
#ifdef LP_PIPELINE
	{
		extern uint16_t lp_pub_vc0, lp_pub_vc1, lp_pub_bytes;

		Put16(0x436u, lp_pub_vc0);
		Put16(0x438u, lp_pub_vc1);
		Put16(0x43Au, lp_pub_bytes);
	}
#endif
	for (i = 0; i < 128u; ++i)
		Put32(0x440u + 4u * i, VDP.OAM[i]);
	for (i = 0; i < 256u; ++i)
		Put16(0x640u + 2u * i, VDP.PALETTE[i]);
	for (k = 0; k < 2048u; ++k) {
		uint16_t s = 0;

		for (i = 0; i < 16u; ++i) {
			uint16_t w = VDP.TILE_VRAM[k * 16u + i];

			s = Sum(s, (uint8_t) (w >> 8));
			s = Sum(s, (uint8_t) w);
		}
		Put16(0x840u + 2u * k, s);
	}
	for (k = 0; k < 224u; ++k) {
		uint16_t s = 0;

		for (i = 0; i < 256u; ++i)
			s = Sum(s, VDP.BITMAP_VRAM_8BIT[k * 256u + i]);
		Put16(0x1840u + 2u * k, s);
	}
	{
		uint16_t r[42];
		unsigned n = 0;

		r[n++] = VDP.BG_CTRL;
		for (i = 0; i < 4u; ++i)
			r[n++] = VDP.BG_SCROLL[i];
		r[n++] = VDP.BG_SUBPAL[0];
		r[n++] = VDP.BG_SUBPAL[1];
		r[n++] = VDP.OBJ_CTRL;
		r[n++] = VDP.OBJ_SUBPAL[0];
		r[n++] = VDP.OBJ_SUBPAL[1];
		r[n++] = VDP.CHARBASE;
		r[n++] = VDP.BLEND;
		r[n++] = VDP.LAYER_CTRL;
		r[n++] = VDP.SCREENPRIO;
		r[n++] = VDP.BACKDROP_A;
		r[n++] = VDP.BACKDROP_B;
		r[n++] = VDP.BM_CTRL;
		r[n++] = VDP.BM_SUBPAL;
		for (i = 0; i < 4u; ++i) {
			r[n++] = VDP.BM_SCROLLX[i];
			r[n++] = VDP.BM_SCROLLY[i];
			r[n++] = VDP.BM_SCREENX[i];
			r[n++] = VDP.BM_SCREENY[i];
			r[n++] = VDP.BM_WIDTH[i];
			r[n++] = VDP.BM_HEIGHT[i];
		}
		for (i = 0; i < n; ++i)
			Put16(0x1A00u + 2u * i, r[i]);
	}
	for (;;)
		;
}

#endif
