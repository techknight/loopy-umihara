// Umihara Kawase for the Casio Loopy
// Copyright (C) 2026 Derek Quenneville
// SPDX-License-Identifier: GPL-2.0-or-later
//
// `umhost vidcmp ROM LAST [EVERY [DIR [F1,F2,...]]]`: runs the game from
// reset to hook frame LAST with the Loopy renderer (platform/lp_snesvid.c)
// converting every frame into the modelled Loopy VDP (host/lp_video_host.c),
// and compares the VDP's picture with the reference renderer
// (src/snes/ppu_render.c) pixel for pixel every EVERY frames (default 1).
// The reference has the candidate differences applied that the port takes
// by default: V1, no darkening below the water line (the V-IRQ brightness
// is left out). Frames listed are written to DIR as fNNNNN.ppm (Loopy
// model), ref/fNNNNN.ppm and diff/fNNNNN.ppm (differing pixels red).
// VID_DUMPBAD=n also writes the first n frames that differ.

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "snes/bus.h"
#include "snes/io.h"
#include "snes/run.h"
#include "snes/ppu_render.h"

#include "lp_video.h"
#include "lp_snesvid.h"
#include "lp_video_host.h"

int VidCmp(int argc, char **argv);

// UM_INPUT=file: the pad schedule `umhost boot` takes (host/main.c), applied
// at the same point, so input-driven screens are compared too.
void LoadInput(const char *path);
uint16_t InputFor(unsigned long frame);
uint16_t InputPad(unsigned long frame);
void HostSramIn(void);
void HostSramOut(void);
static int have_input;

#define NPX (UM_SCREEN_W * UM_SCREEN_H)

static unsigned long every = 1;
static const char *dir;
static unsigned long list[4096];
static int nlist;
static int dumpbad;
static unsigned long buckets_frames[512], buckets_exact[512];
static double buckets_eq[512];
static unsigned long total_frames, total_exact;
static double total_eq;
static unsigned long printed, print_max = 300;
// Frames compared, by [a palette fallback this frame][exact].
static unsigned long fallback_tab[2][2];

static void WritePpm(const char *path, const uint16_t *px, const uint16_t *other)
{
	FILE *f = fopen(path, "wb");
	int n;

	if (!f)
		return;
	fprintf(f, "P6\n%d %d\n255\n", UM_SCREEN_W, UM_SCREEN_H);
	for (n = 0; n < NPX; ++n) {
		unsigned r = px[n] & 31, g = (px[n] >> 5) & 31, b = (px[n] >> 10) & 31;

		if (other && other[n] != px[n]) {
			fputc(255, f);
			fputc(0, f);
			fputc(0, f);
			continue;
		}
		if (other) {
			r /= 3;
			g /= 3;
			b /= 3;
		}
		fputc((int) ((r << 3) | (r >> 2)), f);
		fputc((int) ((g << 3) | (g >> 2)), f);
		fputc((int) ((b << 3) | (b >> 2)), f);
	}
	fclose(f);
}

// VID_OAMDUMP=F: what an OAMDUMP=F cartridge build writes to save RAM
// (platform/lp_oamdump.c, same layout), from this model, into
// VID_OAMDUMP_OUT (default oamdump_host.bin). The VDP's memory is the
// model's as published for frame F-1, as the cartridge reads it back.
static uint8_t odump[0x2000];
static unsigned long odump_from;

static uint16_t OdSum(uint16_t s, uint8_t b)
{
	return (uint16_t) (((s << 1) | (s >> 15)) + b);
}

static void OPut16(unsigned at, uint16_t v)
{
	odump[at] = (uint8_t) (v >> 8);
	odump[at + 1] = (uint8_t) v;
}

static void OPut32(unsigned at, uint32_t v)
{
	OPut16(at, (uint16_t) (v >> 16));
	OPut16(at + 2, (uint16_t) v);
}

static void OamDump(unsigned long f)
{
	uint32_t oam[128];
	uint16_t cs[3];
	unsigned b, i;

	if (!odump_from || f != odump_from)
		return;
	b = 0;
	memcpy(odump + b, "OAM3", 4);
	OPut32(b + 4, (uint32_t) f);
	memcpy(odump + b + 8, um_ppu.oam, 0x220);
	odump[b + 0x228] = um_ppu.reg[0x01];
	odump[b + 0x229] = um_ppu.reg[0x02];
	odump[b + 0x22A] = um_ppu.reg[0x03];
	odump[b + 0x22B] = 0;
	OPut16(b + 0x22C, um_ppu.oam_reload);
	LP_VideoObjState(oam, cs);
	for (i = 0; i < 128; ++i)
		OPut32(b + 0x230 + 4 * i, oam[i]);
	for (i = 0; i < 3; ++i)
		OPut16(b + 0x430 + 2 * i, cs[i]);
	{
		const uint8_t *tile, *bitmap;
		const uint16_t *pal;
		const uint32_t *voam;
		unsigned k;

		LP_ModelMemory(&tile, &bitmap, &pal, &voam);
		for (i = 0; i < 128; ++i)
			OPut32(0x440 + 4 * i, voam[i]);
		for (i = 0; i < 256; ++i)
			OPut16(0x640 + 2 * i, pal[i]);
		for (k = 0; k < 2048; ++k) {
			uint16_t s = 0;

			for (i = 0; i < 32; ++i)
				s = OdSum(s, tile[k * 32 + i]);
			OPut16(0x840 + 2 * k, s);
		}
		for (k = 0; k < 224; ++k) {
			uint16_t s = 0;

			for (i = 0; i < 256; ++i)
				s = OdSum(s, bitmap[k * 256 + i]);
			OPut16(0x1840 + 2 * k, s);
		}
	}
	{
		uint16_t r[42];

		LP_ModelRegs(r);
		for (i = 0; i < 42; ++i)
			OPut16(0x1A00 + 2 * i, r[i]);
	}
	{
		const char *path = getenv("VID_OAMDUMP_OUT") ? getenv("VID_OAMDUMP_OUT") : "oamdump_host.bin";
		FILE *o = fopen(path, "wb");

		if (o) {
			fwrite(odump, 1, sizeof odump, o);
			fclose(o);
			fprintf(stderr, "vidcmp: sprite and VDP state of frame %lu -> %s\n", f, path);
		}
	}
}

// UM_HUD_AT=F=m,F=m,...: the HUD's place (lp_snesvid_hud_mode) set to m at
// hook frame F, as Start+R would, to test the step itself.
static unsigned long hud_at_f[16];
static int hud_at_m[16], hud_at_n;

static void Frame(unsigned long f)
{
	static uint16_t model[NPX], ref[NPX];
	int listed = 0, i, n;
	unsigned long eq = 0, rows = 0, first_row = 0;

	unsigned objpal0 = lp_sv_stats.obj_pal, hilow0 = lp_sv_stats.bg1_hi_low;
	int fallback;

	if (have_input)
		um_io.joy[0] = InputPad(f + 1);   // read after this frame's NMI
	for (i = 0; i < hud_at_n; ++i)
		if (hud_at_f[i] == f)
			lp_snesvid_hud_mode = hud_at_m[i];
	LP_SnesVideoFrame();
	OamDump(f);
	LP_VideoPresent();
	// Whether this frame needed a palette the Loopy layer could not give
	// (a sprite engine's 5th, or a 5th high-priority BG1 palette).
	fallback = lp_sv_stats.obj_pal != objpal0 || lp_sv_stats.bg1_hi_low != hilow0;
	for (i = 0; i < nlist; ++i)
		if (list[i] == f)
			listed = 1;
	if (!listed && f % every)
		return;
	LP_ModelRender(model);
	for (n = 0; n < NPX; ++n) {
		uint16_t c = model[n];

		model[n] = (uint16_t) (((c >> 10) & 31) | (c & 0x03E0) | ((c & 31) << 10));
	}
	{
		uint8_t save = um_io.nmitimen;

		um_io.nmitimen &= (uint8_t) ~0x20;   // V1: no V-IRQ brightness
		um_ppu_render(ref);
		um_io.nmitimen = save;
	}
	for (n = 0; n < NPX; ++n) {
		if (model[n] == ref[n]) {
			++eq;
		} else if (n / UM_SCREEN_W + 1 > (int) rows) {
			if (!rows)
				first_row = (unsigned long) (n / UM_SCREEN_W);
			rows = (unsigned long) (n / UM_SCREEN_W) + 1;
		}
	}
	if (f / 100 < 512) {
		buckets_frames[f / 100]++;
		buckets_eq[f / 100] += (double) eq / NPX;
		if (eq == NPX)
			buckets_exact[f / 100]++;
	}
	++total_frames;
	total_eq += (double) eq / NPX;
	if (eq == NPX)
		++total_exact;
	++fallback_tab[fallback][eq == NPX];
	if (eq != NPX && printed < print_max) {
		printf("f%lu: %lu/%d equal (%.2f%%), differing rows %lu-%lu\n", f, eq, NPX, 100.0 * eq / NPX,
		       first_row, rows - 1);
		++printed;
	}
	if (dir && (listed || (eq != NPX && dumpbad > 0))) {
		char path[700];

		if (!listed)
			--dumpbad;
		if (getenv("VID_REFONLY")) {
			// Only the reference, as DIR/fNNNNN.ppm (tools/loopycmp.py).
			snprintf(path, sizeof path, "%s/f%05lu.ppm", dir, f);
			WritePpm(path, ref, NULL);
			return;
		}
		snprintf(path, sizeof path, "%s/f%05lu.ppm", dir, f);
		WritePpm(path, model, NULL);
		snprintf(path, sizeof path, "%s/ref/f%05lu.ppm", dir, f);
		WritePpm(path, ref, NULL);
		snprintf(path, sizeof path, "%s/diff/f%05lu.ppm", dir, f);
		WritePpm(path, ref, model);
	}
}

int VidCmp(int argc, char **argv)
{
	static uint8_t rom[0x100200];
	FILE *f = fopen(argv[2], "rb");
	size_t n;
	const uint8_t *data = rom;
	unsigned long last = strtoul(argv[3], NULL, 0);
	uint32_t r;
	unsigned b;

	if (!f) {
		perror(argv[2]);
		return 2;
	}
	n = fread(rom, 1, sizeof rom, f);
	fclose(f);
	if (n == 0x100200) {
		data = rom + 0x200;
		n = 0x100000;
	}
	if (argc >= 5)
		every = strtoul(argv[4], NULL, 0);
	if (!every)
		every = 1;
	if (argc >= 6)
		dir = argv[5];
	if (argc >= 7) {
		const char *p = argv[6];

		while (*p && nlist < 4096) {
			list[nlist++] = strtoul(p, (char **) &p, 10);
			if (*p == ',')
				++p;
		}
	}
	if (getenv("VID_DUMPBAD"))
		dumpbad = atoi(getenv("VID_DUMPBAD"));
	if (getenv("VID_OAMDUMP"))
		odump_from = strtoul(getenv("VID_OAMDUMP"), NULL, 0);
	// VID_PRINT=n: list up to n differing frames (300 by default).
	if (getenv("VID_PRINT"))
		print_max = strtoul(getenv("VID_PRINT"), NULL, 0);
	if (getenv("UM_OAM_ROTATE"))
		um_ppu_obj_rotation = atoi(getenv("UM_OAM_ROTATE"));
	// The cartridge draws the water's wave row every frame instead of the
	// original's 30 Hz strobe (DIFFERENCES.md). The comparison runs with
	// the original's behaviour, so it still proves the picture exact;
	// UM_WAVE_STEADY=1 measures the deviation instead.
	lp_snesvid_wave_steady = getenv("UM_WAVE_STEADY")
	                         ? atoi(getenv("UM_WAVE_STEADY")) : 0;
	// The owner's additions are off too unless asked for: the title's
	// controls (UM_HELP=1) and the HUD's place (UM_HUD=1 or 2).
	lp_snesvid_help = getenv("UM_HELP") ? atoi(getenv("UM_HELP")) : 0;
	lp_snesvid_hud_mode = getenv("UM_HUD") ? atoi(getenv("UM_HUD")) : 0;
	if (getenv("UM_HUD_AT")) {
		const char *p = getenv("UM_HUD_AT");

		while (*p && hud_at_n < 16) {
			char *e;

			hud_at_f[hud_at_n] = strtoul(p, &e, 10);
			if (*e != '=')
				break;
			hud_at_m[hud_at_n++] = (int) strtol(e + 1, &e, 10);
			p = *e == ',' ? e + 1 : e;
		}
	}
	if (dir) {
		char cmd[700];

		snprintf(cmd, sizeof cmd, "mkdir -p '%s/ref' '%s/diff'", dir, dir);
		if (system(cmd) != 0)
			fprintf(stderr, "vidcmp: cannot create %s\n", dir);
	}
	um_reset(data, (uint32_t) n);
	HostSramIn();
	LP_SnesVideoInit();
	if (getenv("UM_INPUT")) {
		LoadInput(getenv("UM_INPUT"));
		have_input = 1;
		um_io.joy[0] = InputPad(1);
	}
	um_on_frame = Frame;
	r = um_run_frames(last);
	HostSramOut();
	printf("per 100 frames: frames compared, exact, mean equal\n");
	for (b = 0; b < 512; ++b)
		if (buckets_frames[b])
			printf("  %5u-%5u: %4lu frames, %4lu exact, %.3f%%\n", b * 100, b * 100 + 99, buckets_frames[b],
			       buckets_exact[b], 100.0 * buckets_eq[b] / (double) buckets_frames[b]);
	printf("all: %lu frames, %lu exact, mean %.3f%% equal; exit %08X\n", total_frames, total_exact,
	       total_frames ? 100.0 * total_eq / (double) total_frames : 0.0, (unsigned) r);
	printf("palette fallbacks: frames with one %lu (%lu of them differ), without %lu (%lu differ)\n",
	       fallback_tab[1][0] + fallback_tab[1][1], fallback_tab[1][0],
	       fallback_tab[0][0] + fallback_tab[0][1], fallback_tab[0][0]);
	printf("stats: frames %u full %u mode %u bg1_layout %u bg1_lines %u bg1_hi_low %u bg1_full %u bg1_lost %u "
	       "obj_low %u obj_pal %u obj_cache %u obj_size %u bm_full %u chars8 %u cells4 %u\n",
	       (unsigned) lp_sv_stats.frames, (unsigned) lp_sv_stats.full, (unsigned) lp_sv_stats.mode,
	       (unsigned) lp_sv_stats.bg1_layout, (unsigned) lp_sv_stats.bg1_lines, (unsigned) lp_sv_stats.bg1_hi_low,
	       (unsigned) lp_sv_stats.bg1_full, (unsigned) lp_sv_stats.bg1_lost, (unsigned) lp_sv_stats.obj_low,
	       (unsigned) lp_sv_stats.obj_pal, (unsigned) lp_sv_stats.obj_cache, (unsigned) lp_sv_stats.obj_size,
	       (unsigned) lp_sv_stats.bm_full, (unsigned) lp_sv_stats.chars8, (unsigned) lp_sv_stats.cells4);
	printf("sprites moved to the other engine for a palette slot: %u\n", (unsigned) lp_sv_stats.obj_moved);
	printf("sprites moved to the other engine to free a slot for others: %u\n",
	       (unsigned) lp_sv_stats.obj_swapped);
	{
		extern unsigned long um_sv_keep_why[4];

		printf("groups kept: no slot %lu, BG1 high cell %lu, overlap waiting %lu, overlap order %lu\n",
		       um_sv_keep_why[0], um_sv_keep_why[1], um_sv_keep_why[2], um_sv_keep_why[3]);
	}
	printf("bitmaps: bg2 lines %u px %u cells %u; bg3 lines %u px %u cells %u; strip draws %u\n",
	       (unsigned) lp_sv_stats.bm_lines[1], (unsigned) lp_sv_stats.bm_px[1], (unsigned) lp_sv_stats.bm_cells[1],
	       (unsigned) lp_sv_stats.bm_lines[2], (unsigned) lp_sv_stats.bm_px[2], (unsigned) lp_sv_stats.bm_cells[2],
	       (unsigned) lp_sv_stats.strip_draws);
	printf("char uploads a frame: at most %lu (%lu bytes); frames over a PIPELINE half (256 / 8 KB) %lu, "
	       "the first at present %lu; over the whole queue (512 / 16 KB) %lu\n",
	       lp_host_tq.max_n, lp_host_tq.max_bytes, lp_host_tq.over_half, lp_host_tq.first_over_half,
	       lp_host_tq.over_whole);
	if (lp_host_tq.over_half) {
		unsigned long k;

		printf("  over a half at presents:");
		for (k = 0; k < lp_host_tq.over_half && k < 64; ++k)
			printf(" %lu", lp_host_tq.over_at[k]);
		printf("\n");
	}
	return r ? 1 : 0;
}
