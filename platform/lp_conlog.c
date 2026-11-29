// Umihara Kawase for the Casio Loopy
// Copyright (C) 2026 Derek Quenneville
// SPDX-License-Identifier: GPL-2.0-or-later
//
// The console speed log (CONLOG=1). The game itself is unchanged: from
// power-on it shows the title and then plays its attract demos, the same
// frames every time, so a console and an emulator running this ROM do the
// same work and their logs compare window for window. Every 128 game frames
// one record goes into the cartridge's save RAM below the game's own 2 KB
// (0x1800, src/snes/bus.h); tools/conlog.py reads a dump of it.
//
// What decides the speed is how many TV fields a game frame takes. The
// frame waits for the vertical blank in bios_vsync() (LP_VideoFlip), and
// the BIOS keeps interrupts off for long stretches in there, which on the
// console merges ITU1's 2 ms ticks (the 2 ms clock loses time inside the
// wait, never outside it). So the log never times the wait. A frame's work
// is the time from one vsync's return to the next vsync's call, all of it
// with interrupts on; it starts in the blank, so it ends in the field it
// fills, and a frame whose work is w takes ceil(w / one field) fields.
// The record keeps the sum and the worst of w, the fields its frames took,
// and how many frames went past one field. (A field load runs one game
// frame for seconds with the screen off, as the SNES does, so a frame's
// fields are counted out rather than capped.)
//
// Layout, big-endian (save RAM at 0x02000000):
//   0x0000  'U' 'M' 'C' '3'
//   0x0004  u32 records written (bumped after each record is complete)
//   0x0008  u32 frames a record (128; 169 records reach game frame 21632,
//           past the attract run's last demo at six minutes)
//   0x000C  u32 clock counts a second (LP_CLOCK_FINE_HZ)
//   0x0010  u32 counts in one field, as the thresholds were set
//   0x0014  char[12] __DATE__, the build
//   0x0020  records of 36 bytes, 169 of them, to 0x17E4 (the 28 bytes
//           after are the WCR3TEST report, platform/lp_wcr3.c):
//           u32 core   um_run_frames (the game, its I/O and sound commands)
//           u32 video  LP_SnesVideoFrame (the picture into the VDP's shadows)
//           u32 flip   LP_VideoFlip after the vsync (the shadows into the VDP)
//           u32 work   sum of w
//           u32 worst  the largest w
//           u32 wall   the whole window by the clock, waits included (low on
//                      the console by the merged ticks; checks the fields)
//           u32 game   um_frame at the record's end
//           u32 fields the fields its frames took (the first frame of all
//                      counts one: its start is not timed)
//           u16 over   frames past one field
//           u8  field  the game's current field number ($025B) at the
//                      record's end (docs/wram.md)
//           u8  frames
// ('UMC2' logs had 64 frames a record and u16 frames there.)
//
// The window starts at the first frame, so record n covers loop frames
// 128n+1 .. 128n+128 and the first holds the boot's screens.

#ifdef LP_CONLOG

#include <stdint.h>

#include "loopy.h"

#include "lp_clock.h"
#include "lp_conlog.h"
#include "lp_wcr3.h"
#include "snes/bus.h"
#include "snes/run.h"

// AUTOPILOT builds play a whole game (tools/gen_autopilot.py): 255 frames a
// record (the record's frame count is a byte) reach game frame 43095.
#ifdef LP_AUTOPILOT
#define REC_FRAMES 255u
#else
#define REC_FRAMES 128u
#endif
#define LOG_BASE   0x02000000ul
#define LOG_END    0x02001800ul   // the game's battery RAM starts here
#define HDR_SIZE   0x20u
#define REC_SIZE   36u
#define REC_MAX    ((LOG_END - LOG_BASE - HDR_SIZE) / REC_SIZE)

// One field, taken as 1/60 s (LoopyMSE's is 263 lines of 1013 cycles,
// 16.65 ms). The threshold only has to fall between whole fields; a frame
// whose work lands within a few hundredths of a millisecond of a boundary
// may be counted on the wrong side, and tools/conlog.py checks the fields
// against the wall clock.
#define FIELD_COUNTS ((uint32_t) (LP_CLOCK_FINE_HZ / 60u))

static uint32_t rec_core, rec_video, rec_flip, rec_work, rec_worst, rec_wall0, rec_fields;
static uint16_t rec_over, rec_frames;
static uint32_t ret_at, call_at, recs;
// started: frames presented before LP_ConLogInit (a WCR3TEST screen) are
// not the game's and are not logged.
static uint8_t have_ret, full, started;

static void Put32(uint8_t *p, uint32_t v)
{
	p[0] = (uint8_t) (v >> 24);
	p[1] = (uint8_t) (v >> 16);
	p[2] = (uint8_t) (v >> 8);
	p[3] = (uint8_t) v;
}

static void Put16(uint8_t *p, uint16_t v)
{
	p[0] = (uint8_t) (v >> 8);
	p[1] = (uint8_t) v;
}

void LP_ConLogInit(void)
{
	uint8_t *s = (uint8_t *) LOG_BASE;
	static const char date[] = __DATE__;
	unsigned i;

	// The records only: the bytes after the last one hold the WCR3TEST
	// report (platform/lp_wcr3.c), written before this.
	for (i = 0; i < HDR_SIZE + REC_MAX * REC_SIZE; ++i)
		s[i] = 0;
	Put32(s + 0x08, REC_FRAMES);
	Put32(s + 0x0C, LP_CLOCK_FINE_HZ);
	Put32(s + 0x10, FIELD_COUNTS);
	for (i = 0; i < 12 && date[i]; ++i)
		s[0x14 + i] = (uint8_t) date[i];
	s[0] = 'U'; s[1] = 'M'; s[2] = 'C'; s[3] = '3';
	rec_wall0 = LP_ClockFine();
	started = 1;
}

void LP_ConLogPhases(uint32_t core, uint32_t video)
{
	rec_core += core;
	rec_video += video;
#ifdef LP_PIPELINE
	// No vsync wait splits the frames: a frame's work is its two phases.
	if (started && !full) {
		uint32_t w = core + video;

		rec_work += w;
		if (w > rec_worst)
			rec_worst = w;
	}
#endif
}

#ifdef LP_PIPELINE
static void Flush(void);

// PIPELINE=1: a frame's fields are the blanks the clock interrupt counted
// since the previous frame was queued, so the record's fields are the
// fields its frames took, as LP_ConLogVsyncCall counts them otherwise.
void LP_ConLogPipeFrame(uint32_t fields_total)
{
	static uint32_t last;
	static uint8_t have;
	uint32_t f;

	if (!started || full) {
		last = fields_total;
		have = 1;
		return;
	}
	f = have ? fields_total - last : 1;
	last = fields_total;
	have = 1;
	rec_fields += f;
	if (f > 1)
		++rec_over;
	if (++rec_frames >= REC_FRAMES)
		Flush();
}
#endif

static void Flush(void)
{
	uint8_t *p = (uint8_t *) (LOG_BASE + HDR_SIZE + recs * REC_SIZE);
	uint32_t now = LP_ClockFine();

	Put32(p + 0, rec_core);
	Put32(p + 4, rec_video);
	Put32(p + 8, rec_flip);
	Put32(p + 12, rec_work);
	Put32(p + 16, rec_worst);
	Put32(p + 20, now - rec_wall0);
	Put32(p + 24, (uint32_t) um_frame);
	Put32(p + 28, rec_fields);
	Put16(p + 32, rec_over);
	p[34] = um_wram[0x025B];   // the current field number (docs/wram.md)
	p[35] = (uint8_t) rec_frames;
	++recs;
	Put32((uint8_t *) LOG_BASE + 4, recs);
	if (recs >= REC_MAX)
		full = 1;
#ifdef LP_WCR3TEST
	LP_Wcr3Note();
#endif
	rec_core = rec_video = rec_flip = rec_work = rec_worst = rec_fields = 0;
	rec_over = 0;
	rec_frames = 0;
	rec_wall0 = now;
}

void LP_ConLogVsyncCall(void)
{
	if (!started)
		return;
	call_at = LP_ClockFine();
	if (full)
		return;
	if (have_ret) {
		uint32_t w = call_at - ret_at, x = w, f = 1;

		rec_work += w;
		if (w > rec_worst)
			rec_worst = w;
		if (w > FIELD_COUNTS)
			++rec_over;
		// ceil(w / one field), at least one; by subtraction, since the
		// SH-1 divides in software and a frame is rarely past a few.
		while (x > FIELD_COUNTS) {
			x -= FIELD_COUNTS;
			++f;
		}
		rec_fields += f;
	} else {
		rec_fields += 1;
	}
	if (++rec_frames >= REC_FRAMES)
		Flush();
}

void LP_ConLogVsyncReturn(void)
{
	if (!started)
		return;
	ret_at = LP_ClockFine();
	have_ret = 1;
}

void LP_ConLogFlipEnd(void)
{
#ifndef LP_PIPELINE
	// (PIPELINE=1 publishes from the clock interrupt, untimed.)
	if (started && !full)
		rec_flip += LP_ClockFine() - ret_at;
#endif
}

#endif
