// Umihara Kawase for the Casio Loopy
// Copyright (C) 2026 Derek Quenneville
// SPDX-License-Identifier: GPL-2.0-or-later
//
// Reference renderer: draws the SNES picture from the PPU state the
// translated game code produced (src/snes/io.h) -- VRAM, CGRAM, OAM,
// register values, and the HDMA tables the channels point at. Mode 1 as
// this game uses it (docs/video-design.md). Used on the host to check that
// state against the original's screenshots, and as the definition the
// Loopy renderer is measured against; it is not fast.

#ifndef UM_SNES_PPU_RENDER_H
#define UM_SNES_PPU_RENDER_H

#include <stdint.h>

#define UM_SCREEN_W 256
#define UM_SCREEN_H 224

// Render into out[y * 256 + x] as RGB555 (bit 0-4 red, 5-9 green, 10-14
// blue: the SNES's BGR555 order is kept), brightness applied.
void um_ppu_render(uint16_t *out);

// Per-line values the HDMA channels produce this frame (exposed for the
// Loopy renderer): main screen layers, BG scroll, brightness.
typedef struct {
	uint8_t main[UM_SCREEN_H];
	uint8_t sub[UM_SCREEN_H];
	uint16_t hofs[4][UM_SCREEN_H];
	uint16_t vofs[4][UM_SCREEN_H];
	uint8_t bright[UM_SCREEN_H];
} um_lines_t;

void um_ppu_lines(um_lines_t *l);

// OAM priority rotation ($2103 bit 7: the first sprite is OAMADD / 2).
// Settled by comparing renders with the original (docs/video-design.md
// open question); 1 applies it.
extern int um_ppu_obj_rotation;

#endif
