// Umihara Kawase for the Casio Loopy
// Copyright (C) 2026 Derek Quenneville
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
#include "lp_conlog.h"
#include "lp_input.h"
#include "lp_video.h"
#include "lp_snesvid.h"   // video: the SNES picture (LP_BARS=1 shows the cost bars instead)
#include "lp_wcr3.h"

#include "snes/run.h"
#include "snes/io.h"
#include "lp_snespad.h"

extern const uint8_t um_rom_image[];
extern const uint8_t um_rom_image_end[];

#ifdef LP_AUTOPILOT
// AUTOPILOT=1: the pad comes from a compiled-in schedule (src/um_gen/
// autopilot.h, tools/gen_autopilot.py) instead of the controller: the word
// for game frame f + 1 is latched before the frame that reads it, as
// `umhost boot` does with UM_INPUT, so the cartridge plays the schedule
// exactly as the host and the original do (a measurement build).
#include "autopilot.h"

static uint16_t AutoPad(unsigned long frame)
{
	static unsigned i;
	static uint16_t v;

	while (i < LP_AUTOPILOT_N && lp_autopilot[i][0] <= frame)
		v = lp_autopilot[i++][1];
	return v;
}
#endif

#ifdef LP_PROFILE
// Sampling profile of the core (PROFILE=1): LP_ProfTick() runs from the 2 ms
// clock interrupt and counts where the core is (src/snes/run.h markers).
// Collected over game frames PROF_FROM..PROF_TO (the attract demo's
// gameplay), then written to save RAM for tools/prof_read.py.
// (LoopyMSE reaches game frame ~2300 by its frame 6800 in this build.)
#define PROF_FROM 2050ul
#define PROF_TO   2280ul
#define PROF_BUCKETS 128
static uint32_t prof_hist[PROF_BUCKETS];
static uint32_t prof_total, prof_io, prof_interp, prof_loop, prof_present, prof_other;
static volatile uint8_t prof_on;
// Per-frame milliseconds over the same frames (LP_ClockMS): core, video
// conversion (LP_SnesVideoFrame), present (vsync wait and publish).
static uint32_t prof_frames, prof_core_sum, prof_core_max, prof_video_sum, prof_video_max;
static uint32_t prof_present_sum, prof_present_max;
// Samples inside the video conversion by part (lp_snesvid.c VPROF markers
// 0x3E0-0x3E7).
static uint32_t prof_vid[16];

void LP_ProfTick(void)
{
	uint16_t w;

	if (!prof_on)
		return;
	++prof_total;
	if (um_prof_io)
		++prof_io;
	w = um_prof_where;
	if (w == UM_PROF_INTERP)
		++prof_interp;
	else if (w == UM_PROF_LOOP)
		++prof_loop;
	else if (w == UM_PROF_PRESENT)
		++prof_present;
	else if (w >= 0x3E0 && w < 0x3F0)
		++prof_vid[w - 0x3E0];
	else if (w == 0)
		++prof_other;
	else if (w - 1 < PROF_BUCKETS)
		++prof_hist[w - 1];
}

static void ProfPut32(uint8_t *p, uint32_t v)
{
	p[0] = (uint8_t) (v >> 24);
	p[1] = (uint8_t) (v >> 16);
	p[2] = (uint8_t) (v >> 8);
	p[3] = (uint8_t) v;
}

static void ProfDump(void)
{
	uint8_t *s = (uint8_t *) 0x02000000;
	unsigned i;

	s[0] = 'U'; s[1] = 'M'; s[2] = 'P'; s[3] = '2';
	ProfPut32(s + 4, prof_total);
	ProfPut32(s + 8, prof_io);
	ProfPut32(s + 12, prof_interp);
	ProfPut32(s + 16, prof_loop);
	ProfPut32(s + 20, prof_present);
	ProfPut32(s + 24, prof_other);
	ProfPut32(s + 28, PROF_BUCKETS);
	for (i = 0; i < PROF_BUCKETS; ++i)
		ProfPut32(s + 32 + 4 * i, prof_hist[i]);
	// Timing block after the buckets (tools/prof_read.py).
	s += 32 + 4 * PROF_BUCKETS;
	s[0] = 'U'; s[1] = 'M'; s[2] = 'V'; s[3] = '1';
	ProfPut32(s + 4, prof_frames);
	ProfPut32(s + 8, prof_core_sum);
	ProfPut32(s + 12, prof_core_max);
	ProfPut32(s + 16, prof_video_sum);
	ProfPut32(s + 20, prof_video_max);
	ProfPut32(s + 24, prof_present_sum);
	ProfPut32(s + 28, prof_present_max);
	s[32] = 'V'; s[33] = 'P'; s[34] = 'R'; s[35] = 'T';
	for (i = 0; i < 16; ++i)
		ProfPut32(s + 36 + 4 * i, prof_vid[i]);
}
#endif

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
	LP_CartWaitInit();    // the cartridge at one wait state (lp_wcr3.c)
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

#ifdef LP_WCR3TEST
	LP_Wcr3Test();        // WCR3TEST=1: the cartridge at one wait state (lp_wcr3.c)
#endif
	um_reset(um_rom_image, (uint32_t) (um_rom_image_end - um_rom_image));
	LP_TRACE(3);
#ifndef LP_BARS
	LP_SnesVideoInit();   // video: the SNES picture from here on
#endif
	LP_ConLogInit();      // CONLOG=1: the console speed log (lp_conlog.c)

	{
		uint32_t present_ms = 0;

		for (;;) {
			uint32_t t0 = LP_ClockMS();
			uint32_t r = 0;
			uint32_t ms, t1;
#ifdef LP_BARS
			int i;
#endif
#ifdef LP_CONLOG
			uint32_t f0 = LP_ClockFine(), f1, f2, fw;
#endif

#ifndef LP_NOCORE
#ifdef LP_AUTOPILOT
			um_io.joy[0] = AutoPad(um_frame + 1);
#else
			um_io.joy[0] = LP_SnesPad();   // read by the kernel at 80:80FB
#endif
			r = um_run_frames(1);
#endif
#ifdef LP_CONLOG
			f1 = LP_ClockFine();
			fw = f1;   // where the video phase starts (PIPELINE: after the wait)
#endif
#ifdef LP_PROFILE
			if (frames == PROF_FROM)
				prof_on = 1;
			if (frames == PROF_TO) {
				prof_on = 0;
				ProfDump();
			}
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

#ifdef LP_BARS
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
#else
#ifdef LP_PIPELINE
			// PIPELINE=1: the last frame's picture is published in a blank
			// while this frame's game logic and conversion run; the staging
			// it was published from is a snapshot (lp_video.c), so only
			// LP_VideoQueue below waits for it, to commit this one.
#ifdef LP_CONLOG
			fw = LP_ClockFine();
#endif
#endif
			// Video: this frame's SNES picture into staged Loopy layers
			// (platform/lp_snesvid.c). Counted as "other" by the profile.
			LP_SnesVideoFrame();
#ifdef LP_OAMDUMP
			LP_OamDump();       // OAMDUMP=F: the sprite state into save RAM
#endif
#endif
#ifdef LP_CONLOG
			f2 = LP_ClockFine();
			LP_ConLogPhases(f1 - f0, f2 - fw);
#endif
			{
				uint32_t t2 = LP_ClockMS();

#ifdef LP_PROFILE
				um_prof_where = UM_PROF_PRESENT;
#endif
#ifdef LP_PIPELINE
				LP_VideoQueue();
				LP_ConLogPipeFrame(LP_VideoFields());
#else
				LP_VideoPresent();
#endif
#ifdef LP_PROFILE
				um_prof_where = 0;
				if (prof_on) {
					uint32_t vms = t2 - t1, pms = LP_ClockMS() - t2;

					++prof_frames;
					prof_core_sum += ms;
					prof_video_sum += vms;
					prof_present_sum += pms;
					if (ms > prof_core_max)
						prof_core_max = ms;
					if (vms > prof_video_max)
						prof_video_max = vms;
					if (pms > prof_present_max)
						prof_present_max = pms;
				}
#endif
				(void) t2;
			}
			present_ms = LP_ClockMS() - t1;
		}
	}
}
