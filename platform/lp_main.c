// Umihara Kawase for the Casio Loopy
// SPDX-License-Identifier: GPL-2.0-or-later
//
// Entry point. Runs the translated game (docs/port-design.md) one frame per
// video frame. Rendering from the SNES PPU state comes with
// docs/video-design.md; for now the screen shows the core's cost: the top
// bar is the milliseconds the last game frame took (one pixel each, the
// tick marks every 16.7 ms), the second the frame count in binary.
//

#include <string.h>

#include "loopy.h"

#include "lp_platform.h"
#include "lp_clock.h"
#include "lp_input.h"
#include "lp_video.h"

#include "snes/run.h"

extern const uint8_t um_rom_image[];
extern const uint8_t um_rom_image_end[];

#define C_BAR    1
#define C_TICK   2
#define C_BIT    3
#define C_BG     4
#define C_HELD   5

static void FbBox(int x, int y, int w, int h, uint8_t c)
{
	uint8_t *fb = LP_Fb();
	int r;

	if (w <= 0 || h <= 0)
		return;
	for (r = 0; r < h; ++r)
		memset(fb + (y + r) * LP_FB_W + x, c, (size_t) w);
	LP_FbTouch(x, y, w, h);
}

int main(void)
{
	unsigned long frames = 0;

	LP_TRACE(1);
	LP_VideoInit();
	LP_InputInit();
	LP_SoundInit();
	LP_ClockInit();
	LP_TRACE(2);

	LP_PalSet(C_BAR, RGB555(31, 20, 0));
	LP_PalSet(C_TICK, RGB555(31, 31, 31));
	LP_PalSet(C_BIT, RGB555(0, 24, 31));
	LP_PalSet(C_BG, RGB555(4, 4, 8));
	LP_PalSet(C_HELD, RGB555(4, 28, 8));

	um_reset(um_rom_image, (uint32_t) (um_rom_image_end - um_rom_image));
	LP_TRACE(3);

	{
		uint32_t present_ms = 0;

		for (;;) {
			uint32_t t0 = LP_ClockMS();
			uint32_t r = 0;
			uint32_t ms, t1;
			int i;

#ifndef LP_NOCORE
			r = um_run_frames(1);
#endif
			t1 = LP_ClockMS();
			ms = t1 - t0;
			++frames;
			if (r) {
				LP_TRACE_RAW(0xDEAD);
				LP_TRACE_RAW((uint16_t) (r >> 16));
				LP_TRACE_RAW((uint16_t) r);
				for (;;)
					LP_VideoPresent();
			}

			// Bars: core time (orange), last loop's draw + present time
			// (green); ticks every 17 px (one field is 16.7 ms); the loop
			// count in binary, bit 0 at the right.
			LP_FbClear();
			FbBox(0, 0, 256, 28, C_BG);
			FbBox(0, 2, ms > 256 ? 256 : (int) ms, 6, C_BAR);
			FbBox(0, 10, present_ms > 256 ? 256 : (int) present_ms, 6, C_HELD);
			for (i = 16; i < 256; i += 17)
				FbBox(i, 0, 1, 2, C_TICK);
			for (i = 0; i < 16; ++i)
				if (frames & (1ul << i))
					FbBox(242 - i * 16, 20, 14, 6, C_BIT);
			LP_VideoPresent();
			present_ms = LP_ClockMS() - t1;
		}
	}
}
