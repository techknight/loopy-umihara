// Umihara Kawase for the Casio Loopy
// SPDX-License-Identifier: GPL-2.0-or-later
//
// Entry point. For now (Phase 0) a bring-up ROM: a 16-step grey ramp proves
// BM0 and the palette path, a row of boxes lights with the pad's twelve
// buttons, and Start plays a note through the sound driver -- which proves
// the SCI1 transmitter, the ITU1 tick and the vector table in one go.
//

#include <string.h>

#include "loopy.h"

#include "lp_platform.h"
#include "lp_clock.h"
#include "lp_input.h"
#include "lp_video.h"

#include "lps.h"

int LP_SoundUp(void);

#define C_DARK   16
#define C_HELD   17

static void FbBox(int x, int y, int w, int h, uint8_t c)
{
	uint8_t *fb = LP_Fb();
	int r;

	for (r = 0; r < h; ++r)
		memset(fb + (y + r) * LP_FB_W + x, c, (size_t) w);
	LP_FbTouch(x, y, w, h);
}

int main(void)
{
	static const uint16_t pad_bits[12] = {
		GAMEPAD_BTN_UP, GAMEPAD_BTN_DOWN, GAMEPAD_BTN_LEFT, GAMEPAD_BTN_RIGHT,
		GAMEPAD_BTN_A, GAMEPAD_BTN_B, GAMEPAD_BTN_C, GAMEPAD_BTN_D,
		GAMEPAD_BTN_LTRIG, GAMEPAD_BTN_RTRIG, GAMEPAD_BTN_START,
		GAMEPAD_BTN_DETECT
	};
	unsigned note_left = 0;
	unsigned i;

	LP_TRACE(1);
	LP_VideoInit();
	LP_TRACE(2);
	LP_InputInit();
	LP_SoundInit();
	LP_ClockInit();
	LP_TRACE(3);

	for (i = 1; i < 16; ++i)
		LP_PalSet(i, RGB555(i * 2, i * 2, i * 2));
	LP_PalSet(C_DARK, RGB555(4, 4, 10));
	LP_PalSet(C_HELD, RGB555(4, 28, 8));

	for (;;) {
		uint16_t held = LP_PadHeld();
		uint16_t edges = LP_PadEdges();
		int x;

		LP_FbClear();
		for (x = 0; x < 16; ++x)
			FbBox(x * 16, 0, 16, 24, (uint8_t) x);
		for (i = 0; i < 12; ++i)
			FbBox(16 + (int) i * 18, 48, 14, 14,
			      (held & pad_bits[i]) ? C_HELD : C_DARK);

		if ((edges & GAMEPAD_BTN_START) && LP_SoundUp()) {
			if (note_left)
				LPS_NoteOff(0, 60);
			LPS_NoteOn(0, 60);
			note_left = 10;
		}
		if (note_left && --note_left == 0)
			LPS_NoteOff(0, 60);

		LP_VideoPresent();
	}
}
