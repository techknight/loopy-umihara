// Umihara Kawase for the Casio Loopy
// Copyright (C) 2026 Derek Quenneville
// SPDX-License-Identifier: GPL-2.0-or-later
//
// Reset, dispatch and the frame hook for the translated game code.

#include <string.h>

#include "snes/bus.h"
#include "snes/cpu.h"
#include "snes/apu.h"
#include "snes/interp.h"
#include "snes/io.h"
#include "snes/run.h"
#include "snes/hand.h"
#include "recomp.h"

// On-chip on the cartridge (UM_ONCHIP, bus.h): the registers are loaded
// and stored at every chunk entry and exit.
UM_ONCHIP um_cpu_t cpu = { 0 };
// On a 1 KB boundary: the console's work RAM opens one 1 KB row at a time,
// so the direct page and the game's other low variables ($0000-$03FF)
// share one row instead of straddling two (tools/loopy.ld .um_wram; .bss
// would undo the alignment). um_reset clears it.
#ifdef CASIO_LOOPY
__attribute__((section(".um_wram"), aligned(1024)))
#endif
uint8_t um_wram[UM_WRAM_SIZE];
#ifndef CASIO_LOOPY
uint8_t um_sram[UM_SRAM_SIZE];   // cartridge builds: Loopy save RAM (bus.h)
#endif
const uint8_t *um_rom;
uint32_t um_rom_size;
// Read on every ROM table access through a bank: on-chip too.
UM_ONCHIP const uint8_t *um_rombank[64] = { 0 };

long um_budget;
uint32_t um_hook_pc;
// S after the innermost pending nested call's push, 0xFFFF with none
// (um_ncall, src/snes/xlat.h): each call level restores it on the way out.
UM_ONCHIP uint16_t um_nest_stop = 0xFFFFu;
unsigned long um_frame;
void (*um_on_frame)(unsigned long frame);

static uint32_t pc_now;
static unsigned long frames_left;
unsigned long um_stat_dispatch;
unsigned long um_stat_cache_miss;   // host: PC lookups the cache did not hold
// Host: the run loop's chunk calls by what the last chunk handed back
// (UM_STAT_* in run.h): a direct block or a PC, in the same chunk or
// another, and of the PCs those right after a JSR or JSL (returns).
unsigned long um_stat_xfer[UM_STAT_N];
#ifdef CASIO_LOOPY
// Room on the C stack for another nested call (um_ncall): the stack pointer
// above um_nest_floor (tools/loopy.ld: the 8 KB stack keeps 3 KB below it
// for what runs under a chunk).
extern char um_nest_floor[];
static inline int um_nest_room(void)
{
	uint32_t sp;

	__asm__ ("mov r15,%0" : "=r" (sp));
	return sp > (uint32_t) um_nest_floor;
}
#else
#include <stdio.h>
#include <stdlib.h>
// Nested chunk calls (um_ncall): depth now, the deepest, the calls the
// limit sent back unnested, those made over a gone frame (xlat.h), the
// chunks um_nest ran, the calls whose frame went without a return, and PCs
// a chunk returned with another bank in PB (none expected).
unsigned um_nest_depth, um_nest_max;
unsigned long um_nest_refused, um_nest_dead, um_stat_nest_steps, um_stat_nest_gone, um_stat_pb_mismatch;

// An ADC or SBC translated binary-only (tools/recomp65816.py, decimal
// windows) ran with decimal mode set: the translation's proof is wrong, so
// stop the host run at once with the instruction's address.
void um_dflag_trap(uint32_t pc)
{
	fprintf(stderr, "decimal mode set at %02X:%04X, translated binary-only (frame %lu)\n",
	        (unsigned) (pc >> 16), (unsigned) (pc & 0xFFFF), (unsigned long) um_frame);
	exit(3);
}

// An access translated for a proved data bank (tools/recomp65816.py
// db_analysis) ran with another: the proof is wrong, so stop at once.
void um_db_trap(uint32_t pc, unsigned want, unsigned db)
{
	fprintf(stderr, "data bank %02X at %02X:%04X, translated for class %02X (frame %lu)\n",
	        db, (unsigned) (pc >> 16), (unsigned) (pc & 0xFFFF), want, (unsigned long) um_frame);
	exit(3);
}

// Each level's return address and S, for the report below.
static uint32_t um_nest_ret[UM_NEST_LIMIT];
static uint16_t um_nest_s[UM_NEST_LIMIT];

// A call the depth limit sent back unnested: count it, and print the first
// few with the 65816 stack and the levels (host).
static void um_nest_refuse(void)
{
	if (++um_nest_refused <= 2) {
		unsigned i;

		fprintf(stderr, "nest limit: frame %lu S=%04X PB=%02X stack:", um_frame,
		        (unsigned) cpu.s, (unsigned) cpu.pb);
		for (i = 1; i <= 16 && cpu.s + i < 0x2000u; ++i)
			fprintf(stderr, " %02X", um_wram[cpu.s + i]);
		fprintf(stderr, "\nnest levels (return, S after the push):");
		for (i = 0; i < um_nest_depth; ++i)
			fprintf(stderr, " %06X/%04X", (unsigned) um_nest_ret[i], (unsigned) um_nest_s[i]);
		fprintf(stderr, "\n");
	}
}
#endif
#ifdef UM_HOST
// Host: run-loop returns by return address (UM_RET_SITES, um_dump_ret_sites):
// [0] into the chunk that returned, [1] into another; ROM banks $00-$3F.
static uint32_t (*ret_sites)[2];
// Host: dispatches by target block (UM_STEP_SITES): [0] direct, [1] by PC.
static uint32_t (*step_sites)[2];
// Host: nested calls by return address (UM_NCALL_SITES).
static uint32_t *ncall_sites;
unsigned long um_stat_ncall;
#define RET_INDEX(a) ((((a) >> 16) & 0x3Fu) << 15 | ((a) & 0x7FFFu))
#endif
// Where the core is, for a sampling profiler (platform PROFILE builds):
// 1 + chunk index while a chunk runs, UM_PROF_INTERP in the interpreter,
// 0 in the run loop itself. um_prof_io is set inside I/O handling.
volatile uint16_t um_prof_where;
volatile uint8_t um_prof_io;
volatile uint16_t um_prof_block;

#ifdef UM_WIDTH_CHECK
#include <stdio.h>
// An instruction translated for one M (or X) width ran with the other
// (src/snes/xlat.h UM_WCHECK_*): print the address once, with the frame.
void um_width_trap(uint32_t pc, int want_m, int want_x)
{
	static uint32_t seen[512];
	static unsigned n;
	unsigned i;

	for (i = 0; i < n; ++i)
		if (seen[i] == pc)
			return;
	if (n < 512)
		seen[n++] = pc;
	fprintf(stderr, "width %02X:%04X frame %lu: translated for %s=%d, ran with M=%d X=%d\n",
	        (unsigned) (pc >> 16), (unsigned) (pc & 0xFFFF), um_frame,
	        want_m >= 0 ? "M" : "X", want_m >= 0 ? want_m : want_x, cpu.m, cpu.xf);
}
#endif

// Blocks reached by a PC (returns, indirect jumps, the frame hook): a
// direct-mapped cache of PC -> chunk and block number in front of a binary
// search of the generated block table. Transfers known when the code was
// generated skip both (UM_DIRECT, run.h). A PC with no block is cached too
// (chunk NO_BLOCK): the interpreter returns here after every instruction it
// steps, and without that each one paid the whole search (30% of the
// console's time in the attract run's field-3 demo, which ran outside the
// translation). The table never changes, so a miss stays a miss.
// 256 entries (3 KB of RAM): with returns and calls kept in the chunks the
// loops resolve about 30 PCs a game frame, and over the movie 2823M
// schedule this misses 0.56 times a frame (1024 entries: 0.15).
#define CACHE_SIZE 256u
#define NO_BLOCK   0xFFFFu
#ifdef UM_HOST
#include <stdio.h>
#include <stdlib.h>
static uint32_t last_chunk, last_e;   // the chunk call that returned r
#endif
typedef struct {
	uint32_t pc;                 // normalised ($80-$FF banks folded), or ~0
	uint32_t (*fn)(uint32_t);
	uint16_t chunk, e;
} um_cache_t;
static um_cache_t cache[CACHE_SIZE];

static const um_block_t *FindBlock(uint32_t a)
{
	int lo = 0, hi = UM_NBLOCKS - 1;

	while (lo <= hi) {
		int mid = (lo + hi) / 2;

		if (a < um_blocks[mid].addr)
			hi = mid - 1;
		else if (a > um_blocks[mid].addr)
			lo = mid + 1;
		else
			return &um_blocks[mid];
	}
	return 0;
}

#ifdef UM_HOST
#include <stdlib.h>
#include "um_patches.h"
#endif

void um_reset(const uint8_t *rom, uint32_t size)
{
#ifdef UM_HOST
	// The port's changes to the ROM's data (tools/um_patches.py), made to
	// the loaders' own copy; the cartridge's image has them built in
	// (tools/gen_romdata.py).
	// UM_NO_PATCHES=1 leaves the image as loaded (only the data: the
	// translated code keeps the patched string pointer), to see what the
	// patches change.
	if (!getenv("UM_NO_PATCHES")) {
		unsigned k;

		for (k = 0; k < sizeof um_patches / sizeof um_patches[0]; ++k)
			if (um_patches[k].off + um_patches[k].n <= size)
				memcpy((uint8_t *) rom + um_patches[k].off,
				       um_patch_bytes + um_patches[k].at, um_patches[k].n);
	}
#endif
	um_replay_menu = 0;
	um_rom = rom;
	um_rom_size = size;
	{
		unsigned i;

		for (i = 0; i < CACHE_SIZE; ++i)
			cache[i].pc = 0xFFFFFFFFu;
	}
	{
		unsigned b;

		for (b = 0; b < 64; ++b)
			um_rombank[b] = rom + ((b << 15) & UM_ROM_MASK);
	}
	memset(&cpu, 0, sizeof cpu);
	memset(um_wram, 0, sizeof um_wram);
	um_io_reset();
	cpu.e = 1;
	cpu.m = cpu.xf = 1;
	cpu.i = 1;
	cpu.s = 0x01FF;
	cpu.pb = 0;
	pc_now = um_rd16(0x00FFFC);
	um_frame = 0;
	um_nest_stop = 0xFFFFu;
}

int um_hook_frame(uint16_t pc16)
{
	// 80:80EA LDA $0200 / 80:80ED CMP $0200 / 80:80F0 BEQ: still waiting
	// while $0200 equals the byte in A.
	if ((cpu.a & 0xFF) != um_wram[0x0200])
		return 0;
	++um_frame;
#ifdef UM_HOST
	um_apu_frame();   // the cartridge ticks the sound model from its timer
#endif
	if (um_on_frame)
		um_on_frame(um_frame);
	if (frames_left)
		--frames_left;
	// NMI (native mode): push PB, PC, P; I set, D clear; vector 00:FFEA.
	// The original takes it after the CMP at 80:80ED, returning to the BEQ
	// at 80:80F0 with Z and C set by the equal compare (its stack at frame
	// 2 holds $80F0: mesen/wram_trace.lua DUMP_AT=2 against the port).
	um_io.nmi_flag = 0x80;
	if (!(um_io.nmitimen & 0x80)) {
		// No NMI to take; if the host wanted this frame to be the last,
		// stop here and resume at the same wait next call.
		if (!frames_left) {
			um_hook_pc = ((uint32_t) cpu.pb << 16) | pc16 | UM_EXIT_FRAME;
			return 2;
		}
		return 0;
	}
	cpu.n = 0;
	cpu.z = 1;
	cpu.c = 1;
	um_push8(cpu.pb);
	um_push16((uint16_t) (pc16 + 3));
	um_push8(um_getp());
	cpu.i = 1;
	cpu.dflag = 0;
	cpu.pb = 0;
	um_hook_pc = um_rd16(0x00FFEA);
	// Return 2 when the host's frames are done: the NMI handler then runs
	// at the start of the next um_run_frames call.
	if (frames_left)
		return 1;
	um_hook_pc |= UM_EXIT_FRAME;
	return 2;
}

#ifdef UM_HOST
// "BBAAAA same other" for every return address the run loop resolved.
void um_dump_ret_sites(const char *path)
{
	FILE *f;
	uint32_t i;

	if (ret_sites && (f = fopen(path, "w"))) {
		fprintf(f, "# return address (after a JSR/JSL), run-loop returns: into the same chunk, another\n");
		for (i = 0; i < (1u << 21); ++i)
			if (ret_sites[i][0] | ret_sites[i][1])
				fprintf(f, "%06X %u %u\n", (unsigned) ((i >> 15) << 16 | 0x8000u | (i & 0x7FFFu)),
				        (unsigned) ret_sites[i][0], (unsigned) ret_sites[i][1]);
		fclose(f);
	}
	if (ncall_sites && (f = fopen(getenv("UM_NCALL_SITES"), "w"))) {
		fprintf(f, "# return address of a nested call (its site + 3 or 4), calls\n");
		for (i = 0; i < (1u << 21); ++i)
			if (ncall_sites[i])
				fprintf(f, "%06X %u\n", (unsigned) ((i >> 15) << 16 | 0x8000u | (i & 0x7FFFu)),
				        (unsigned) ncall_sites[i]);
		fclose(f);
	}
	if (step_sites && getenv("UM_STEP_SITES") && (f = fopen(getenv("UM_STEP_SITES"), "w"))) {
		fprintf(f, "# block address, dispatches to it: direct, by PC\n");
		for (i = 0; i < (1u << 21); ++i)
			if (step_sites[i][0] | step_sites[i][1])
				fprintf(f, "%06X %u %u\n", (unsigned) ((i >> 15) << 16 | 0x8000u | (i & 0x7FFFu)),
				        (unsigned) step_sites[i][0], (unsigned) step_sites[i][1]);
		fclose(f);
	}
}
#endif

// A result the loops stop on: exit bits other than UM_EXIT_MISS (a direct
// block's chunk number never reaches them).
#define STOPS(r) (!((r) & UM_DIRECT_BIT) && ((r) & UM_EXIT_STOP))

// One dispatch: the chunk for r, a direct block or a PC, and what it
// returned. A PC with no block comes back with UM_EXIT_MISS, and a PC with
// that bit has one instruction interpreted. Never called with a stop.
static inline uint32_t Step(uint32_t r)
{
	uint32_t chunk, e;

	if (r & UM_DIRECT_BIT) {
		chunk = (r >> 16) & 0x7FFFu;
		e = r & 0xFFFFu;
	} else if (!(r & UM_EXIT_MASK)) {
		uint32_t a = r & 0x7FFFFFu;
		um_cache_t *h = &cache[(a ^ (a >> 11)) & (CACHE_SIZE - 1u)];

#ifdef UM_HOST
		// Every chunk returns a PC with its bank in PB (an RTS keeps it,
		// the rest set it); nested calls rely on that (um_ncall).
		if (cpu.pb != (uint8_t) (r >> 16))
			++um_stat_pb_mismatch;
#endif
		cpu.pb = (uint8_t) (r >> 16);
		if (h->pc != a) {
			const um_block_t *b = FindBlock(a);

#ifdef UM_HOST
			++um_stat_cache_miss;
#endif

			h->pc = a;
			if (!b) {
#ifdef UM_HOST
				// UM_INTERP_PCS=1: who handed the loop a PC with no
				// block (tools: coverage of the translation).
				if (getenv("UM_INTERP_PCS"))
					fprintf(stderr, "miss %06X from chunk %u entry %u\n",
					        (unsigned) a, (unsigned) last_chunk, (unsigned) last_e);
#endif
				h->chunk = NO_BLOCK;
				return r | UM_EXIT_MISS;   // no block here: the interpreter steps it
			}
			h->fn = um_chunks[b->chunk].fn;
			h->chunk = b->chunk;
			h->e = b->e;
		}
		chunk = h->chunk;
		if (chunk == NO_BLOCK)
			return r | UM_EXIT_MISS;
		e = h->e;
	} else {
		// UM_EXIT_MISS
		UM_PROF_SET(UM_PROF_INTERP);
		r = um_interp_step(r & 0xFFFFFF);
		UM_PROF_SET(UM_PROF_LOOP);
		return r;
	}
#ifdef UM_HOST
	um_budget = 5000000;
	++um_stat_dispatch;
	if (r & UM_DIRECT_BIT) {
		++um_stat_xfer[chunk == last_chunk ? UM_STAT_DIRECT_SAME : UM_STAT_DIRECT_OTHER];
	} else {
		uint32_t a = r & 0xFFFFFFu;
		int ret = (a & 0xFFFFu) >= 0x8003u &&
		          (um_rd8(a - 3) == 0x20 || um_rd8(a - 3) == 0xFC || um_rd8(a - 4) == 0x22);

		++um_stat_xfer[chunk == last_chunk ? UM_STAT_PC_SAME : UM_STAT_PC_OTHER];
		if (ret) {
			++um_stat_xfer[chunk == last_chunk ? UM_STAT_RET_SAME : UM_STAT_RET_OTHER];
			if (!ret_sites && getenv("UM_RET_SITES"))
				ret_sites = calloc(1u << 21, sizeof *ret_sites);
			if (ret_sites && (a & 0x7FFFFFu) < 0x400000u)
				++ret_sites[RET_INDEX(a)][chunk == last_chunk ? 0 : 1];
		}
	}
	last_chunk = chunk;
	last_e = e;
	{
		// UM_STEP_SITES: dispatches by target block address.
		static int want = -1;
		static uint32_t (*addr_of)[512];
		uint32_t a;

		if (want < 0)
			want = getenv("UM_STEP_SITES") != NULL;
		if (!want)
			goto counted;
		if (!addr_of) {
			unsigned i;

			addr_of = calloc(UM_NCHUNKS, sizeof *addr_of);
			step_sites = calloc(1u << 21, sizeof *step_sites);
			for (i = 0; i < UM_NBLOCKS; ++i)
				if (um_blocks[i].e < 512)
					addr_of[um_blocks[i].chunk][um_blocks[i].e] = um_blocks[i].addr;
		}
		a = e < 512 ? addr_of[chunk][e] : 0;
		if (a < 0x400000u)
			++step_sites[RET_INDEX(a)][(r & UM_DIRECT_BIT) ? 0 : 1];
	}
counted:
#endif
	UM_PROF_SET((uint16_t) (1 + chunk));
	r = um_chunks[chunk].fn(e);
	UM_PROF_SET(UM_PROF_LOOP);
	return r;
}

UM_RAMFN uint32_t um_run_frames(unsigned long frames)
{
	// r is what the last chunk returned: a direct block, a PC, or a PC with
	// exit bits. Frames end only in the frame hook, which returns a PC
	// (with UM_EXIT_FRAME on the last), so r is a PC whenever the loop ends.
	uint32_t r = pc_now;

	frames_left = frames;
	while (frames_left) {
		if (STOPS(r)) {
			pc_now = r & 0xFFFFFF;
			UM_PROF_SET(0);
			return r;
		}
		r = Step(r);
	}
	pc_now = r & ~UM_EXIT_FRAME;
	UM_PROF_SET(0);
	return 0;
}

// A nested call's dispatch (um_ncall below, tools/recomp65816.py call):
// the callee's chunk returned r, not the call's return address ret (its
// block address, bank folded). Dispatch as the run loop would until a chunk
// hands back ret (0: the caller goes on there). Hand r up instead (to the
// caller, which returns it, and so on to an outer call or the run loop) on
// a stop, or once the call's frame is gone: s is S after the call pushed
// its return address (um_nest_stop at this level), and S above it means
// the address was pulled without a return to it (routines that read inline
// data after their JSR, or drop their return to go elsewhere).
UM_RAMFN uint32_t um_nest(uint32_t r, uint32_t ret, uint16_t s)
{
	for (;;) {
		if ((r & 0xFF7FFFFFu) == ret)
			return 0;
		if (STOPS(r) || cpu.s > s) {
#ifdef UM_HOST
			if (!STOPS(r))
				++um_stat_nest_gone;
#endif
			return r;
		}
#ifdef UM_HOST
		++um_stat_nest_steps;
#endif
		r = Step(r);
	}
}

// A nested call from translated code (tools/recomp65816.py call), after the
// call's push and XL_SAVE: start is the callee, a direct block or a PC, and
// ret its return address (block address, bank folded). Returns 0 when the
// callee returned to ret (the caller reloads its registers and goes on
// there); otherwise what the caller returns to its own caller: start when
// the call may not nest (the innermost pending call's frame is gone, see
// xlat.h, or no stack room), else what um_nest stopped on. Whether a call
// nests changes only which loop dispatches what: each takes a PC to its
// block as the run loop does.
UM_ONCHIP_FN uint32_t um_ncall(uint32_t start, uint32_t ret)
{
	uint16_t os = um_nest_stop, s = cpu.s;
	uint32_t r;

#ifdef CASIO_LOOPY
	if (s >= os || !um_nest_room())
		return start;
#else
	if (s >= os) {
		++um_nest_dead;
		return start;
	}
	if (um_nest_depth >= UM_NEST_LIMIT) {
		um_nest_refuse();
		return start;
	}
	um_nest_ret[um_nest_depth] = ret;
	um_nest_s[um_nest_depth] = s;
	if (++um_nest_depth > um_nest_max)
		um_nest_max = um_nest_depth;
	++um_stat_ncall;
	{
		static int want = -1;

		if (want < 0 && (want = getenv("UM_NCALL_SITES") != NULL))
			ncall_sites = calloc(1u << 21, sizeof *ncall_sites);
	}
	if (ncall_sites && ret < 0x400000u)
		++ncall_sites[RET_INDEX(ret)];
#endif
	um_nest_stop = s;
	if (start & UM_DIRECT_BIT)
		r = um_chunks[(start >> 16) & 0x7FFFu].fn(start & 0xFFFFu);
	else
		r = start;
	r = (r & 0xFF7FFFFFu) == ret ? 0 : um_nest(r, ret, s);
	um_nest_stop = os;
#ifndef CASIO_LOOPY
	--um_nest_depth;
#endif
	return r;
}
