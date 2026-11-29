// Umihara Kawase for the Casio Loopy
// Copyright (C) 2026 Derek Quenneville
// SPDX-License-Identifier: GPL-2.0-or-later
//
// SNES I/O state the translated code drives (src/snes/io.c) and the
// renderer reads.

#ifndef UM_SNES_IO_H
#define UM_SNES_IO_H

#include <stdint.h>

typedef struct {
	uint8_t reg[0x40];          // last value written to $2100-$213F
	uint8_t vram[0x10000];      // 32K words
	uint8_t cgram[0x200];       // 256 colours, BGR555 little-endian
	uint8_t oam[0x220];
	uint16_t vram_addr;
	uint16_t oam_addr, oam_reload;
	uint8_t oam_half;
	uint16_t cg_addr;
	uint16_t scroll[8];         // BG1H, BG1V, BG2H, BG2V, BG3H, BG3V, BG4H, BG4V
	uint8_t scroll_latch, bghofs_latch;
	int16_t m7a;
	int8_t m7b;
	uint8_t m7_latch;
	uint32_t cg_writes;
	uint8_t coldata[3];         // $2132's fixed colour: red, green, blue (0-31)
} um_ppu_t;

typedef struct {
	uint8_t nmitimen, hdmaen, memsel;
	uint8_t nmi_flag, irq_flag, hvbjoy;
	uint8_t wrmpya;
	uint16_t wrdiv, quot, prod_rem;
	uint8_t htime_vtime[4];
	uint8_t dma[8][16];
	uint16_t joy[2];
	uint8_t apu_in[4], apu_out[4];
} um_io_t;

extern um_ppu_t um_ppu;
extern um_io_t um_io;

// For the Loopy renderer (platform/lp_snesvid.c): bit p (word p >> 5, bit
// p & 31) is set when a VRAM byte in page p (bytes p*256 .. p*256+255) is
// written. Only set here and cleared by the renderer; the game never reads
// it, so it changes nothing the verified core does.
extern uint32_t um_vram_dirty[8];

// Called by the renderer once it has taken and cleared the set, so that the
// next write marks its page again (src/snes/io.c VramWrite remembers the
// page it marked last).
void um_vram_dirty_taken(void);

void um_io_reset(void);

#endif
