// Umihara Kawase for the Casio Loopy
// Copyright (C) 2026 Derek Quenneville
// SPDX-License-Identifier: GPL-2.0-or-later
//
// The SNES picture on the Loopy VDP (docs/video-design.md sec. 9): turns
// the PPU state the translated game code leaves (src/snes/io.h) into staged
// Loopy layers. Call LP_SnesVideoFrame() once per game frame, after
// um_run_frames(1), then LP_VideoPresent().

#ifndef LP_SNESVID_H
#define LP_SNESVID_H

#include <stdint.h>

void LP_SnesVideoInit(void);
void LP_SnesVideoFrame(void);

// The wave row on the water surface. The game turns BG3 on for those lines
// only on even frames (`80:E66A-E6E5`), which strobes at 30 Hz. 1 (the
// default, and what the cartridge ships): the lines the other frame shows
// are drawn every frame, so the surface line is simply visible. 0: the
// original's strobe -- what `umhost vidcmp` uses, so the picture is still
// proved exact against the SNES. See DIFFERENCES.md.
//
// The brightness below the water line (decision V1) is not reproduced at
// all: the Loopy has no master brightness, the overlay blend that carries
// the priorities excludes colour math, and mid-frame palette writes glitch
// on hardware (docs/video-design.md sec. 10).
extern int lp_snesvid_wave_steady;

// The owner's additions of 2026-11-28 (DIFFERENCES.md). The controls
// written on the pause screen: 1 on the cartridge, 0 under `umhost vidcmp`
// unless UM_HELP=1. The HUD's place in play: 0 as the SNES, 1 at the top
// and bottom of the screen, 2 hidden; LP_SnesVideoHudCycle steps it (A
// while paused, platform/lp_snespad.c), `umhost vidcmp` takes UM_HUD=n.
extern int lp_snesvid_help;
extern int lp_snesvid_hud_mode;
void LP_SnesVideoHudCycle(void);

// Counters of what the mapping could not express, for the host test and
// the profile (cumulative).
typedef struct {
	uint32_t frames;           // frames converted (not blank)
	uint32_t full;             // full rebuilds (after forced blank)
	uint32_t mode;             // frames not in BG mode 1: nothing shown
	uint32_t bg1_layout;       // frames with a BG1 map shape or char size not mapped
	uint32_t bg1_lines;        // frames with BG1 on for only some lines
	uint32_t bg1_hi_low;       // BG1 priority cells put on the low layer (palslots full)
	uint32_t bg1_full;         // char VRAM exhausted (cache flushed)
	uint32_t bg1_lost;         // cells left empty after a flush (still no room)
	uint32_t obj_low;          // sprite-frames at priority 0/1 (drawn above BG1-lo/BG2)
	uint32_t obj_pal;          // sprites with a fifth palette in their engine
	uint32_t obj_moved;        // ... moved to the other engine instead, exactly
	uint32_t obj_swapped;      // other sprites moved, exactly, to free them a slot
	uint32_t obj_cache;        // sprites dropped: OBJ char window full
	uint32_t obj_size;         // sprites of a size other than 8x8/16x16
	uint32_t bm_full;          // whole-image redraws of a bitmap layer
	uint32_t bm_lines[3];      // image lines drawn or cleared, by SNES BG (1, 2)
	uint32_t bm_px[3];         // pixels decoded by Span, by SNES BG
	uint32_t bm_cells[3];      // changed cells redrawn, by SNES BG
	uint32_t strip_draws;      // BG3 strip renders
	uint32_t chars8, cells4;   // BG1 chars in use now
	uint32_t spot_frames;      // frames with the spotlight (sub-screen OBJ added to BG2)
	uint32_t spot_full;        // lit pixels left unlit: all 128 colour slots taken
	uint32_t math_other;       // frames with colour math the renderer does not draw
} lp_sv_stats_t;

extern lp_sv_stats_t lp_sv_stats;

#endif
