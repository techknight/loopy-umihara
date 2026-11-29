// Umihara Kawase for the Casio Loopy
// Copyright (C) 2026 Derek Quenneville
// SPDX-License-Identifier: GPL-2.0-or-later
//
// Block-level sampling profile of the translated game code (PROFILE=1).
// Each translated block notes its number in um_prof_block
// (tools/recomp65816.py, src/snes/run.h UM_PROF_BLOCK); the 2 ms clock
// interrupt counts the block the core is in while a chunk runs, over game
// frames PROF_FROM..PROF_TO (the attract demo's play, as platform/lp_main.c's
// chunk profile), and then writes the counts to save RAM at offset 0x1000
// for tools/prof_blocks.py:
//   0  magic 'UMB1'
//   4  samples counted (big-endian)
//   8  samples outside chunks in the window
//   12 entries written N (nonzero blocks, in block order, until full)
//   16 N x (block number, samples), big-endian 16-bit each
// It costs one store per block, so it shows where the time goes rather than
// the exact time.

#ifdef LP_PROFILE

#include <stdint.h>

#include "snes/run.h"

#define PROF_FROM 2050ul
#define PROF_TO   2280ul
#define NBLOCKS   8192
// Below the game's own battery RAM at 0x1800 (src/snes/bus.h um_sram).
#define DUMP_AT   0x02001000ul
#define DUMP_CAP  (0x02001800ul - DUMP_AT)

static uint16_t block_hist[NBLOCKS];
static uint32_t counted, outside;
static uint8_t dumped;

static void Put32(uint8_t *p, uint32_t v)
{
	p[0] = (uint8_t) (v >> 24);
	p[1] = (uint8_t) (v >> 16);
	p[2] = (uint8_t) (v >> 8);
	p[3] = (uint8_t) v;
}

static void Dump(void)
{
	uint8_t *s = (uint8_t *) DUMP_AT;
	uint32_t n = 0, i, max = (DUMP_CAP - 16) / 4;

	for (i = 0; i < NBLOCKS && n < max; ++i) {
		if (!block_hist[i])
			continue;
		s[16 + 4 * n] = (uint8_t) (i >> 8);
		s[17 + 4 * n] = (uint8_t) i;
		s[18 + 4 * n] = (uint8_t) (block_hist[i] >> 8);
		s[19 + 4 * n] = (uint8_t) block_hist[i];
		++n;
	}
	s[0] = 'U'; s[1] = 'M'; s[2] = 'B'; s[3] = '1';
	Put32(s + 4, counted);
	Put32(s + 8, outside);
	Put32(s + 12, n);
}

// From the clock interrupt (platform/lp_clock.c).
void LP_ProfBlockTick(void)
{
	uint16_t w;

	if (dumped || um_frame < PROF_FROM)
		return;
	if (um_frame >= PROF_TO) {
		Dump();
		dumped = 1;
		return;
	}
	w = um_prof_where;
	if (w != 0 && w < UM_PROF_PRESENT && um_prof_block < NBLOCKS) {
		if (block_hist[um_prof_block] != 0xFFFF)
			++block_hist[um_prof_block];
		++counted;
	} else {
		++outside;
	}
}

#endif
