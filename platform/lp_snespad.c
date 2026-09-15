// Umihara Kawase for the Casio Loopy
// SPDX-License-Identifier: GPL-2.0-or-later
//
// The Loopy pad as the SNES pad the game reads ($4218/$4219, the kernel's
// read at 80:80FB). What each SNES button does is docs/physics.md "Pad
// bits": B (or X) jumps, A (or Y) casts and holds the line, the D-pad walks,
// climbs, reels and aims, L/R pan the camera, Start pauses and ends the
// demo. Select is not used by the game, and the Loopy has none.
//
// Default mapping (DIFFERENCES.md "Controls"; the owner may change it):
//   Loopy A -> SNES B (jump)      Loopy B -> SNES A (cast / line)
//   Loopy C -> SNES Y (= A)       Loopy D -> SNES X (= B)
//   L -> L, R -> R, Start -> Start, D-pad -> D-pad

#include "loopy.h"

#include "lp_input.h"
#include "lp_snespad.h"

uint16_t LP_SnesPad(void)
{
	uint16_t in = LP_PadHeld();
	uint16_t out = 0;

	// $4219 (high byte): B Y Select Start Up Down Left Right
	if (in & GAMEPAD_BTN_A)     out |= 0x8000;
	if (in & GAMEPAD_BTN_C)     out |= 0x4000;
	if (in & GAMEPAD_BTN_START) out |= 0x1000;
	if (in & GAMEPAD_BTN_UP)    out |= 0x0800;
	if (in & GAMEPAD_BTN_DOWN)  out |= 0x0400;
	if (in & GAMEPAD_BTN_LEFT)  out |= 0x0200;
	if (in & GAMEPAD_BTN_RIGHT) out |= 0x0100;
	// $4218 (low byte): A X L R
	if (in & GAMEPAD_BTN_B)     out |= 0x0080;
	if (in & GAMEPAD_BTN_D)     out |= 0x0040;
	if (in & GAMEPAD_BTN_LTRIG) out |= 0x0020;
	if (in & GAMEPAD_BTN_RTRIG) out |= 0x0010;
	return out;
}
