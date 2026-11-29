// Umihara Kawase for the Casio Loopy
// Copyright (C) 2026 Derek Quenneville
// SPDX-License-Identifier: GPL-2.0-or-later
//
// The Loopy pad as the SNES pad the game reads ($4218/$4219, the kernel's
// read at 80:80FB). What each SNES button does is docs/physics.md "Pad
// bits": B (or X) jumps, A (or Y) casts and holds the line, the D-pad walks,
// climbs, reels and aims, L/R pan the camera, Start pauses and ends the
// demo. The game reads Select only on the pause screen; the Loopy has none.
//
// The face buttons by state (DIFFERENCES.md rows 1, 11, 15, 17):
//   play, and every screen but these two:
//     Loopy A -> SNES B (jump)      Loopy B -> SNES A (cast / line)
//     Loopy C -> SNES Y (= A)       Loopy D -> SNES X (= B)
//     (the owner kept it, 2026-11-22)
//   the pause screen (paused, $0202 bit 9 set at 80:EAD2 and cleared at
//   80:EB28, with no REPLAY menu up), which spells these out
//   (platform/lp_snesvid.c), the owner's requests of 2026-11-28:
//     A steps the HUD's place (LP_SnesVideoHudCycle: as the SNES, at the
//       screen's edges, hidden) and is still SNES B, which the pause
//       ignores. (A first try used Start+R.)
//     D is the SNES's Select, which there opens a REPLAY menu (80:EB77-EBC2:
//       82:AB25, or 82:AB17 during a replay). (First asked for R, which
//       pans the camera while paused.)
//   a REPLAY menu (um_replay_menu, src/snes/hand.c): A and D confirm (SNES
//     A), B and C cancel (SNES B), the owner's request of 2026-11-28; the
//     SNES's A takes and its B or Select cancels (docs/disasm.md "Replay
//     menu").
// The D-pad, L, R and Start are the same everywhere.
//
// A face button held when the state changes, whose meaning the change
// alters, is left out until it is let go: the button that opened a menu
// (D, or the title's taking press) would otherwise be a new press of
// another button in it, and the menus take any new press of SNES A or B
// on their first frame.

#include "loopy/constants.h"
#include "lp_input.h"
#include "lp_snespad.h"
#include "lp_snesvid.h"
#include "snes/bus.h"
#include "snes/hand.h"

enum { PAD_PLAY, PAD_PAUSE, PAD_MENU };

static const uint16_t face_btn[4] = {
	GAMEPAD_BTN_A, GAMEPAD_BTN_B, GAMEPAD_BTN_C, GAMEPAD_BTN_D,
};
// The SNES bit each of A, B, C, D gives in each state.
static const uint16_t face_bit[3][4] = {
	{ 0x8000, 0x0080, 0x4000, 0x0040 },   // play: B, A, Y, X
	{ 0x8000, 0x0080, 0x4000, 0x2000 },   // the pause screen: D is Select
	{ 0x0080, 0x8000, 0x8000, 0x0080 },   // a REPLAY menu: A, B, B, A
};

static uint8_t a_prev, state_prev, held_over;

uint16_t LP_SnesPad(void)
{
	uint16_t in = LP_PadHeld();
	uint16_t out = 0;
	unsigned state = um_replay_menu ? PAD_MENU
	               : (um_wram[0x0203] & 0x02) ? PAD_PAUSE : PAD_PLAY;
	unsigned k;
	int a = (in & GAMEPAD_BTN_A) != 0;

	if (state != state_prev) {
		for (k = 0; k < 4; ++k)
			if ((in & face_btn[k]) && face_bit[state][k] != face_bit[state_prev][k])
				held_over |= (uint8_t) (1u << k);
		state_prev = (uint8_t) state;
	}
	for (k = 0; k < 4; ++k) {
		if (!(in & face_btn[k]))
			held_over &= (uint8_t) ~(1u << k);
		else if (!(held_over & (1u << k)))
			out |= face_bit[state][k];
	}
	if (a && !a_prev && state == PAD_PAUSE)
		LP_SnesVideoHudCycle();
	a_prev = (uint8_t) a;

	// $4219 (high byte): B Y Select Start Up Down Left Right
	if (in & GAMEPAD_BTN_START) out |= 0x1000;
	if (in & GAMEPAD_BTN_UP)    out |= 0x0800;
	if (in & GAMEPAD_BTN_DOWN)  out |= 0x0400;
	if (in & GAMEPAD_BTN_LEFT)  out |= 0x0200;
	if (in & GAMEPAD_BTN_RIGHT) out |= 0x0100;
	// $4218 (low byte): A X L R
	if (in & GAMEPAD_BTN_LTRIG) out |= 0x0020;
	if (in & GAMEPAD_BTN_RTRIG) out |= 0x0010;
	return out;
}
