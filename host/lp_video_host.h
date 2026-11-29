// Umihara Kawase for the Casio Loopy
// Copyright (C) 2026 Derek Quenneville
// SPDX-License-Identifier: GPL-2.0-or-later
//
// Host model of the Loopy video backend (host/lp_video_host.c).

#ifndef LP_VIDEO_HOST_H
#define LP_VIDEO_HOST_H

#include <stdint.h>

// The picture the modelled VDP shows now, 256x224, Loopy RGB555 (red in
// bits 10-14).
void LP_ModelRender(uint16_t *out);

// What the modelled VDP holds now (as published): tile VRAM (64 KB),
// bitmap VRAM (128 KB), the palette and the OAM.
void LP_ModelMemory(const uint8_t **tile, const uint8_t **bitmap, const uint16_t **pal, const uint32_t **oam);
// Its display registers, in the order platform/lp_oamdump.c reads them back
// (42 words).
void LP_ModelRegs(uint16_t *r);

// Char uploads per presented frame (lp_video_host.c), against what the
// cartridge's queue holds: a PIPELINE half (256 uploads, 8 KB) and the
// whole queue (512, 16 KB).
typedef struct {
	unsigned long presents, max_n, max_bytes;
	unsigned long over_half, over_whole, first_over_half;
	unsigned long over_at[64];   // the presents over a half, the first 64
} lp_host_tq_stats_t;
extern lp_host_tq_stats_t lp_host_tq;

#endif
