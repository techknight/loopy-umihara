// Umihara Kawase for the Casio Loopy
// SPDX-License-Identifier: GPL-2.0-or-later
//
// The Loopy pad as the SNES pad the game reads ($4218/$4219, the kernel's
// read at 80:80FB). What each SNES button does is docs/physics.md "Pad
// bits": B (or X) jumps, A (or Y) casts and holds the line, the D-pad walks,
// climbs, reels and aims, L/R pan the camera, Start pauses and ends the
// demo. Select is not used by the game, and the Loopy has none.
//
// Mapping (DIFFERENCES.md "Controls"; the owner kept it, 2026-11-22):
//   Loopy A -> SNES B (jump)      Loopy B -> SNES A (cast / line)
//   Loopy C -> SNES Y (= A)       Loopy D -> SNES X (= B)
//   L -> L, R -> R, Start -> Start, D-pad -> D-pad
//
// Start+R (the owner's request, 2026-11-28): hold Start and press R to
// step the HUD's place (LP_SnesVideoHudCycle: as the SNES, at the top and
// bottom of the screen, hidden). So Start is held back while it is down and
// goes to the game for one frame when it is let go, unless R was pressed in
// between; and R does not reach the game while Start is down, nor after a
// press that stepped the HUD until it is let go. A plain Start therefore
// pauses (or starts, or ends a demo) on its release instead of its press.

#include "loopy.h"
#include "lp_input.h"
#include "lp_snespad.h"
#include "lp_snesvid.h"

static uint8_t start_down, start_used, r_prev, r_swallow;

uint16_t LP_SnesPad(void)
{
	uint16_t in = LP_PadHeld();
	uint16_t out = 0;
	int start = (in & GAMEPAD_BTN_START) != 0, r = (in & GAMEPAD_BTN_RTRIG) != 0;
	int r_new = r && !r_prev;

	r_prev = (uint8_t) r;
	if (start) {
		if (!start_down) {
			start_down = 1;
			start_used = 0;
		}
		if (r_new) {
			LP_SnesVideoHudCycle();
			start_used = 1;
			r_swallow = 1;
		}
	} else if (start_down) {
		start_down = 0;
		if (!start_used)
			out |= 0x1000;   // a plain Start: the game sees it now, once
	}
	if (!r)
		r_swallow = 0;

	// $4219 (high byte): B Y Select Start Up Down Left Right
	if (in & GAMEPAD_BTN_A)     out |= 0x8000;
	if (in & GAMEPAD_BTN_C)     out |= 0x4000;
	if (in & GAMEPAD_BTN_UP)    out |= 0x0800;
	if (in & GAMEPAD_BTN_DOWN)  out |= 0x0400;
	if (in & GAMEPAD_BTN_LEFT)  out |= 0x0200;
	if (in & GAMEPAD_BTN_RIGHT) out |= 0x0100;
	// $4218 (low byte): A X L R
	if (in & GAMEPAD_BTN_B)     out |= 0x0080;
	if (in & GAMEPAD_BTN_D)     out |= 0x0040;
	if (in & GAMEPAD_BTN_LTRIG) out |= 0x0020;
	if (r && !r_swallow && !start_down) out |= 0x0010;
	return out;
}
