// Umihara Kawase for the Casio Loopy
// Copyright (C) 2026 Derek Quenneville
// SPDX-License-Identifier: GPL-2.0-or-later
//
// Host harness entry point.
//
// Runs the hardware-free core natively under the sanitisers. Test data here
// is synthetic -- no ROM content is embedded in this repository.
//
//   umhost selftest              synthetic checks
//   umhost rng-check TRACE       replay a trace of $023E (mesen/rng_trace.lua)
//                                through um_rng_next
//   umhost boot ROM FRAMES [OUT] run the translated game code from reset for
//                                FRAMES frames with no input, writing the
//                                same per-frame trace as
//                                mesen/wram_trace.lua (default stdout)
//

#define _POSIX_C_SOURCE 199309L   // clock_gettime under -std=c99

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "um_math.h"
#include "um_rng.h"

#ifdef UM_HAVE_RECOMP
#include "snes/bus.h"
#include "snes/cpu.h"
#include "snes/io.h"
#include "snes/run.h"
#endif

static int failures;

#define CHECK(cond)                                                       \
	do {                                                              \
		if (!(cond)) {                                            \
			printf("FAIL %s:%d: %s\n", __FILE__, __LINE__,    \
			       #cond);                                    \
			++failures;                                       \
		}                                                         \
	} while (0)

static int Selftest(void)
{
	uint16_t q, r;
	uint16_t s;

	CHECK(um_mul8(0xFF, 0xFF) == 0xFE01);
	um_div16(0x1234, 0x10, &q, &r);
	CHECK(q == 0x0123 && r == 0x0004);
	um_div16(0x1234, 0, &q, &r);
	CHECK(q == 0xFFFF && r == 0x1234);
	CHECK(um_m7mul(-2, -3) == 6);
	CHECK(um_m7mul(0x7FFF, -128) == -4194176);

	// Two draws the attract selection was steered with (docs/disasm.md
	// "Built-in demos").
	s = 0x027B;
	CHECK(um_rng_next(&s) == 0x7EC9);
	s = 0x025E;
	CHECK(um_rng_next(&s) == 0x766C);

	if (failures)
		return 1;
	printf("selftest: ok\n");
	return 0;
}

static int RngCheck(const char *path)
{
	FILE *f = fopen(path, "r");
	char line[256];
	int have = 0;
	uint16_t prev = 0;
	unsigned long rows = 0, same = 0, bad = 0;
	unsigned long steps[5] = { 0 };

	if (!f) {
		perror(path);
		return 2;
	}
	while (fgets(line, sizeof line, f)) {
		unsigned long frame;
		unsigned state;
		uint16_t s;
		int n;

		if (line[0] == '#')
			continue;
		if (sscanf(line, "%lu %x", &frame, &state) != 2)
			continue;
		++rows;
		if (have) {
			if (state == prev) {
				++same;
			} else {
				s = prev;
				for (n = 1; n <= 4; ++n) {
					if (um_rng_next(&s) == state)
						break;
				}
				if (n <= 4) {
					++steps[n];
				} else {
					if (bad < 10)
						printf("frame %lu: %04X does not follow %04X within 4 draws\n",
						       frame, state, prev);
					++bad;
				}
			}
		}
		prev = (uint16_t) state;
		have = 1;
	}
	fclose(f);
	printf("rng-check: %lu rows, %lu unchanged, 1 draw %lu, 2 draws %lu, 3 draws %lu, 4 draws %lu, %lu unexplained\n",
	       rows, same, steps[1], steps[2], steps[3], steps[4], bad);
	return bad ? 1 : 0;
}

#ifdef UM_HAVE_RECOMP
static FILE *trace_out;

static uint32_t Fnv(const uint8_t *p, size_t n)
{
	uint32_t h = 2166136261u;

	while (n--)
		h = (h ^ *p++) * 16777619u;
	return h;
}

static unsigned long dump_at;
static const char *dump_path;
static int dump_high;

static void TraceFrame(unsigned long frame)
{
	char high[16] = "-";

	uint8_t copy[0x2000];
	uint32_t low;
	unsigned n, s, top, i;

	if (frame % 30 == 0)
		snprintf(high, sizeof high, "%08X", (unsigned) Fnv(um_wram + 0x2000, 0x1E000));
	// The low hash leaves out (zeroes, on both sides: mesen/wram_trace.lua)
	// bytes no code reads that differ with NMI timing (docs/port-design.md):
	// $0200, which counts NMIs (the original takes extra ones during long
	// loads), and the unused part of each stack -- below each task's saved
	// S in its 64-byte area ($1DF9-$1EF8, tops $1E38 + $40n, S in $1F00+2n)
	// and below the kernel's S down to $1F14.
	memcpy(copy, um_wram, sizeof copy);
	copy[0x200] = 0;
	// $1840-$19FF: the sound routines' work area, which the port's
	// replacement (src/snes/apu.c) keeps only in part (docs/audio-port.md).
	memset(copy + 0x1840, 0, 0x1C0);
	for (n = 0; n < 4; ++n) {
		top = 0x1E38u + 0x40u * n;
		s = (unsigned) (copy[0x1F00 + 2 * n] | (copy[0x1F01 + 2 * n] << 8));
		for (i = top - 0x3Fu; i <= top; ++i)
			if (i <= s)
				copy[i] = 0;
	}
	for (i = 0x1F14; i <= 0x1FFF; ++i)
		if (i <= cpu.s)
			copy[i] = 0;
	low = Fnv(copy, sizeof copy);
	{
		char vram[16] = "-";

		if (frame % 30 == 0)
			snprintf(vram, sizeof vram, "%08X", (unsigned) Fnv(um_ppu.vram, sizeof um_ppu.vram));
		fprintf(trace_out, "%lu %08X %s %02X %04X %02X %04X %04X %08X %08X %s\n", frame,
		        (unsigned) low, high,
		        um_wram[0x200], um_wram[0x23E] | (um_wram[0x23F] << 8), um_wram[0x25B],
		        um_wram[0x204] | (um_wram[0x205] << 8), um_wram[0x240] | (um_wram[0x241] << 8),
		        (unsigned) Fnv(um_ppu.cgram, sizeof um_ppu.cgram),
		        (unsigned) Fnv(um_ppu.oam, sizeof um_ppu.oam), vram);
	}
	if (dump_at && frame == dump_at && dump_path) {
		FILE *d = fopen(dump_path, "w");
		unsigned a, j, last = dump_high ? 0x20000u : 0x2000u;

		if (d) {
			for (a = 0; a < last; a += 32) {
				fprintf(d, "%05X ", a);
				for (j = 0; j < 32; ++j)
					fprintf(d, "%02X", um_wram[a + j]);
				fputc('\n', d);
			}
			fclose(d);
		}
	}
}

// UM_INPUT=file: "frame hexpad" lines (SNES pad word, $4218 | $4219 << 8);
// each value holds from its frame until the next line. Applied at the
// frame hook before the NMI, so the kernel's read in that frame's next
// pass (80:80FB) sees it -- the schedule mesen/input_trace.lua applies to
// the original.
static unsigned long input_frame[4096];
static uint16_t input_pad[4096];
static int input_count;

// Shared with host/vidcmp.c.
void LoadInput(const char *path);
uint16_t InputFor(unsigned long frame);
uint16_t InputPad(unsigned long frame);

void LoadInput(const char *path)
{
	FILE *f = fopen(path, "r");
	char line[128];

	if (!f) {
		perror(path);
		return;
	}
	while (fgets(line, sizeof line, f) && input_count < 4096) {
		unsigned long fr;
		unsigned pad;

		if (line[0] == '#')
			continue;
		if (sscanf(line, "%lu %x", &fr, &pad) == 2) {
			input_frame[input_count] = fr;
			input_pad[input_count] = (uint16_t) pad;
			++input_count;
		}
	}
	fclose(f);
}

uint16_t InputFor(unsigned long frame)
{
	uint16_t v = 0;
	int k;

	for (k = 0; k < input_count && input_frame[k] <= frame; ++k)
		v = input_pad[k];
	return v;
}

// UM_SRAM_IN=file, UM_SRAM_OUT=file: the game's save RAM read after the
// reset and written when the run ends, so a test can carry saved replays
// from one run to the next.
void HostSramIn(void);
void HostSramOut(void);

void HostSramIn(void)
{
	const char *p = getenv("UM_SRAM_IN");
	FILE *f;

	if (p && (f = fopen(p, "rb"))) {
		if (fread(um_sram, 1, UM_SRAM_SIZE, f) != UM_SRAM_SIZE)
			fprintf(stderr, "%s: short\n", p);
		fclose(f);
	}
}

void HostSramOut(void)
{
	const char *p = getenv("UM_SRAM_OUT");
	FILE *f;

	if (p && (f = fopen(p, "wb"))) {
		fwrite(um_sram, 1, UM_SRAM_SIZE, f);
		fclose(f);
	}
}

#ifdef UM_HAVE_RECOMP
// UM_LOOPY_PAD=1: the input file's words are Loopy buttons (GAMEPAD_BTN_*,
// include/loopy/constants.h), turned into the SNES pad by the cartridge's
// own mapping (platform/lp_snespad.c), called once a frame as the
// cartridge calls it.
#include "lp_input.h"
#include "lp_snespad.h"

static uint16_t loopy_held;

uint16_t LP_PadHeld(void)
{
	return loopy_held;
}

uint16_t InputPad(unsigned long frame)
{
	static int loopy = -1;

	if (loopy < 0)
		loopy = getenv("UM_LOOPY_PAD") && atoi(getenv("UM_LOOPY_PAD"));
	if (!loopy)
		return InputFor(frame);
	loopy_held = InputFor(frame);
	return LP_SnesPad();
}
#else
uint16_t InputPad(unsigned long frame)
{
	return InputFor(frame);
}
#endif

static void (*trace_next)(unsigned long);

static void InputFrame(unsigned long frame)
{
	// The pad for frame+1 is latched now: the kernel reads it after this
	// frame's NMI, at the start of the next pass.
	um_io.joy[0] = InputPad(frame + 1);
	if (trace_next)
		trace_next(frame);
}

static int Boot(const char *rom_path, unsigned long frames, const char *out)
{
	FILE *f = fopen(rom_path, "rb");
	static uint8_t rom[0x100200];
	size_t n;
	uint32_t r;
	const uint8_t *data = rom;

	if (!f) {
		perror(rom_path);
		return 2;
	}
	n = fread(rom, 1, sizeof rom, f);
	fclose(f);
	if (n == 0x100200) {
		data = rom + 0x200;
		n = 0x100000;
	}
	if (n != 0x100000) {
		fprintf(stderr, "boot: expected a 1 MB ROM, got %zu bytes\n", n);
		return 2;
	}
	trace_out = out ? fopen(out, "w") : stdout;
	if (!trace_out) {
		perror(out);
		return 2;
	}
	fprintf(trace_out, "# frame low(0000-1FFF) high(2000-1FFFF,every30) 0200 023E 025B 0204 0240 cgram oam vram(every30)\n");
	// UM_DUMP_AT=n UM_DUMP=path [UM_DUMP_HIGH=1]: hex dump of work RAM at
	// frame n, in mesen/wram_trace.lua's format (tools/hexdiff.py).
	if (getenv("UM_DUMP_AT")) {
		dump_at = strtoul(getenv("UM_DUMP_AT"), NULL, 0);
		dump_path = getenv("UM_DUMP");
		dump_high = getenv("UM_DUMP_HIGH") != NULL;
	}
	um_reset(data, (uint32_t) n);
	HostSramIn();
	um_on_frame = TraceFrame;
	if (getenv("UM_INPUT")) {
		LoadInput(getenv("UM_INPUT"));
		trace_next = TraceFrame;
		um_on_frame = InputFrame;
		um_io.joy[0] = InputPad(1);
	}
	r = um_run_frames(frames);
	HostSramOut();
	if (out)
		fclose(trace_out);
	if (r) {
		fprintf(stderr, "boot: stopped at frame %lu, pc %06X, exit %08X "
		        "(A=%04X X=%04X Y=%04X S=%04X D=%04X DB=%02X P=%02X)\n",
		        um_frame, (unsigned) (r & 0xFFFFFF), (unsigned) (r & UM_EXIT_MASK),
		        cpu.a, cpu.x, cpu.y, cpu.s, cpu.d, cpu.db, um_getp());
		return 1;
	}
	fprintf(stderr, "boot: %lu frames\n", um_frame);
	// What ran outside the translation: zero means every instruction of
	// the run had a translated block (docs/port-design.md, coverage).
	{
		extern unsigned long um_interp_count;

		fprintf(stderr, "boot: %lu instructions interpreted\n", um_interp_count);
	}
	{
		extern unsigned um_nest_max;
		extern unsigned long um_nest_refused, um_nest_dead, um_stat_nest_steps, um_stat_nest_gone,
		       um_stat_pb_mismatch;
		double fr = (double) (um_frame ? um_frame : 1);

		extern unsigned long um_stat_cache_miss;

		fprintf(stderr, "boot: chunk calls a frame %.1f: direct same %.1f other %.1f, "
		        "PC same %.1f other %.1f (returns same %.1f other %.1f), PC cache misses %.2f\n",
		        um_stat_dispatch / fr,
		        um_stat_xfer[UM_STAT_DIRECT_SAME] / fr, um_stat_xfer[UM_STAT_DIRECT_OTHER] / fr,
		        um_stat_xfer[UM_STAT_PC_SAME] / fr, um_stat_xfer[UM_STAT_PC_OTHER] / fr,
		        um_stat_xfer[UM_STAT_RET_SAME] / fr, um_stat_xfer[UM_STAT_RET_OTHER] / fr,
		        um_stat_cache_miss / fr);
		extern unsigned long um_stat_ncall;

		fprintf(stderr, "boot: nested calls a frame %.1f\n", um_stat_ncall / fr);
		{
			// I/O writes through um_io_wr (not resolved by the
			// translation), the commonest registers.
			extern unsigned long um_stat_io_by_addr[0x10000], um_stat_io_wr;
			unsigned k, a, best;

			fprintf(stderr, "boot: I/O writes through um_io_wr a frame %.1f; commonest:", um_stat_io_wr / fr);
			for (k = 0; k < 8; ++k) {
				best = 0;
				for (a = 1; a < 0x10000; ++a)
					if (um_stat_io_by_addr[a] > um_stat_io_by_addr[best])
						best = a;
				if (!um_stat_io_by_addr[best])
					break;
				fprintf(stderr, " $%04X %.1f", best, um_stat_io_by_addr[best] / fr);
				um_stat_io_by_addr[best] = 0;
			}
			fprintf(stderr, "\n");
		}
		if (getenv("UM_HAND_CHECK")) {
			extern unsigned long um_hand_checks, um_hand_mismatches;

			fprintf(stderr, "boot: hand-written routines checked against the interpreter: "
			        "%lu calls, %lu differed\n", um_hand_checks, um_hand_mismatches);
		}
		fprintf(stderr, "boot: nested chunk calls: deepest %u, refused at the limit %lu, "
		        "not nested over a gone frame a frame %.1f, chunks run by um_nest a frame %.1f, "
		        "frames gone without a return a frame %.1f, PCs returned with another PB %lu\n",
		        um_nest_max, um_nest_refused, um_nest_dead / fr, um_stat_nest_steps / fr,
		        um_stat_nest_gone / fr, um_stat_pb_mismatch);
	}
	if (getenv("UM_RET_SITES") || getenv("UM_STEP_SITES") || getenv("UM_NCALL_SITES"))
		um_dump_ret_sites(getenv("UM_RET_SITES") ? getenv("UM_RET_SITES") : "/dev/null");
	return 0;
}
#endif

#ifdef UM_HAVE_RECOMP
#include "snes/ppu_render.h"

// `umhost shots ROM LAST DIR F1,F2,...`: run from reset to frame LAST
// (frames counted at the kernel hook, as mesen/screen_trace.lua counts
// them) and render the picture at each listed frame to DIR/fNNNNN.ppm.
static char shot_dir[512];
static unsigned long shot_list[256];
static int shot_count;

// The picture named F is rendered from the state at hook F - shot_shift.
// mesen/screen_trace2.lua names screenshots by the state they were drawn
// from (shift 0, the default); mesen/screen_trace.lua took them inside
// the game code, a frame late or more (UM_SHOT_SHIFT=1 matched most).
static unsigned long shot_shift;

static void ShotFrame(unsigned long hook_frame)
{
	unsigned long frame = hook_frame + shot_shift;
	int i;

	for (i = 0; i < shot_count; ++i) {
		if (shot_list[i] == frame) {
			static uint16_t px[UM_SCREEN_W * UM_SCREEN_H];
			char path[600];
			FILE *f;
			int n;

			um_ppu_render(px);
			snprintf(path, sizeof path, "%s/f%05lu.ppm", shot_dir, frame);
			f = fopen(path, "wb");
			if (!f)
				return;
			fprintf(f, "P6\n%d %d\n255\n", UM_SCREEN_W, UM_SCREEN_H);
			for (n = 0; n < UM_SCREEN_W * UM_SCREEN_H; ++n) {
				unsigned r = px[n] & 31, g = (px[n] >> 5) & 31, b = (px[n] >> 10) & 31;

				fputc((int) ((r << 3) | (r >> 2)), f);
				fputc((int) ((g << 3) | (g >> 2)), f);
				fputc((int) ((b << 3) | (b >> 2)), f);
			}
			fclose(f);
		}
	}
}

static int Shots(const char *rom_path, unsigned long last, const char *dir, const char *list)
{
	FILE *f = fopen(rom_path, "rb");
	static uint8_t rom[0x100200];
	size_t n;
	const uint8_t *data = rom;
	const char *p = list;
	uint32_t r;

	if (!f) {
		perror(rom_path);
		return 2;
	}
	n = fread(rom, 1, sizeof rom, f);
	fclose(f);
	if (n == 0x100200) {
		data = rom + 0x200;
		n = 0x100000;
	}
	snprintf(shot_dir, sizeof shot_dir, "%s", dir);
	if (getenv("UM_OAM_ROTATE"))
		um_ppu_obj_rotation = atoi(getenv("UM_OAM_ROTATE"));
	if (getenv("UM_SHOT_SHIFT"))
		shot_shift = strtoul(getenv("UM_SHOT_SHIFT"), NULL, 0);
	while (*p && shot_count < 256) {
		shot_list[shot_count++] = strtoul(p, (char **) &p, 10);
		if (*p == ',')
			++p;
	}
	um_reset(data, (uint32_t) n);
	um_on_frame = ShotFrame;
	r = um_run_frames(last);
	fprintf(stderr, "shots: %lu frames, exit %08X\n", um_frame, (unsigned) r);
	return r ? 1 : 0;
}

// `umhost oam ROM F1,F2,...`: the visible sprites at those hook frames, in
// the format of mesen/oam_dump.lua.
static unsigned long oam_list[64];
static int oam_count;
static unsigned long oam_last;

static void OamFrame(unsigned long frame)
{
	int i;
	unsigned n;

	for (i = 0; i < oam_count; ++i) {
		if (oam_list[i] != frame)
			continue;
		printf("frame %lu oamaddr %03X reg2103 %02X\n", frame,
		       (unsigned) um_ppu.oam_reload, um_ppu.reg[0x03]);
		for (n = 0; n < 128; ++n) {
			const uint8_t *e = um_ppu.oam + n * 4;
			unsigned hib = (um_ppu.oam[0x200 + n / 4] >> ((n & 3) * 2)) & 3;

			if (e[1] >= 0xE0 && e[1] < 0xF0)
				continue;
			printf("  %3u x %3u y %3u tile %02X attr %02X hi %u\n", n,
			       (unsigned) (e[0] | ((hib & 1) << 8)), e[1], e[2], e[3], hib);
		}
	}
}

static int Oam(const char *rom_path, const char *list)
{
	FILE *f = fopen(rom_path, "rb");
	static uint8_t rom[0x100200];
	size_t n;
	const uint8_t *data = rom;
	const char *p = list;

	if (!f) {
		perror(rom_path);
		return 2;
	}
	n = fread(rom, 1, sizeof rom, f);
	fclose(f);
	if (n == 0x100200) {
		data = rom + 0x200;
		n = 0x100000;
	}
	while (*p && oam_count < 64) {
		oam_list[oam_count] = strtoul(p, (char **) &p, 10);
		if (oam_list[oam_count] > oam_last)
			oam_last = oam_list[oam_count];
		++oam_count;
		if (*p == ',')
			++p;
	}
	um_reset(data, (uint32_t) n);
	um_on_frame = OamFrame;
	return um_run_frames(oam_last + 1) ? 1 : 0;
}

#include <time.h>
#include "snes/interp.h"

// Speed of the translated code on this machine, no tracing: a proxy for
// comparing code generation choices before measuring on the Loopy.
static int Bench(const char *rom_path, unsigned long frames)
{
	FILE *f = fopen(rom_path, "rb");
	static uint8_t rom[0x100200];
	size_t n;
	const uint8_t *data = rom;
	struct timespec t0, t1;
	uint32_t r;
	long budget_used;
	double secs;

	if (!f) {
		perror(rom_path);
		return 2;
	}
	n = fread(rom, 1, sizeof rom, f);
	fclose(f);
	if (n == 0x100200) {
		data = rom + 0x200;
		n = 0x100000;
	}
	um_reset(data, (uint32_t) n);
	clock_gettime(CLOCK_MONOTONIC, &t0);
	r = um_run_frames(frames);
	clock_gettime(CLOCK_MONOTONIC, &t1);
	(void) budget_used;
	secs = (double) (t1.tv_sec - t0.tv_sec) + (double) (t1.tv_nsec - t0.tv_nsec) / 1e9;
	{
		extern unsigned long um_stat_dma_bytes, um_stat_io_wr, um_stat_rd_slow, um_stat_cache_miss;
		double fr = (double) (um_frame ? um_frame : 1);

		printf("bench: %lu frames in %.3f s (%.1f us/frame), chunk calls %lu, interpreted %lu, exit %08X\n",
		       um_frame, secs, secs * 1e6 / fr, um_stat_dispatch, um_interp_count, (unsigned) r);
		printf("bench: per frame: chunk calls %.1f, fast DMA bytes %.1f, I/O writes %.1f, slow reads %.1f\n",
		       (double) um_stat_dispatch / fr, (double) um_stat_dma_bytes / fr,
		       (double) um_stat_io_wr / fr, (double) um_stat_rd_slow / fr);
		printf("bench: per frame: PC cache misses %.1f\n", (double) um_stat_cache_miss / fr);
	}
	return r ? 1 : 0;
}
#endif

int main(int argc, char **argv)
{
#ifdef UM_HAVE_RECOMP
	if (argc >= 4 && strcmp(argv[1], "bench") == 0)
		return Bench(argv[2], strtoul(argv[3], NULL, 0));
	if (argc >= 6 && strcmp(argv[1], "shots") == 0)
		return Shots(argv[2], strtoul(argv[3], NULL, 0), argv[4], argv[5]);
	if (argc >= 4 && strcmp(argv[1], "oam") == 0)
		return Oam(argv[2], argv[3]);
	if (argc >= 4 && strcmp(argv[1], "vidcmp") == 0) {
		extern int VidCmp(int, char **);   // host/vidcmp.c: Loopy renderer vs reference

		return VidCmp(argc, argv);
	}
#endif
	if (argc >= 2 && strcmp(argv[1], "selftest") == 0)
		return Selftest();
	if (argc >= 3 && strcmp(argv[1], "rng-check") == 0)
		return RngCheck(argv[2]);
#ifdef UM_HAVE_RECOMP
	if (argc >= 4 && strcmp(argv[1], "boot") == 0)
		return Boot(argv[2], strtoul(argv[3], NULL, 0), argc >= 5 ? argv[4] : NULL);
#endif
	fprintf(stderr, "usage: umhost selftest | rng-check TRACE | boot ROM FRAMES [OUT]\n");
	return 2;
}
