// Umihara Kawase for the Casio Loopy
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
#include "recomp.h"

um_cpu_t cpu;
uint8_t um_wram[UM_WRAM_SIZE];
#ifndef CASIO_LOOPY
uint8_t um_sram[UM_SRAM_SIZE];   // cartridge builds: Loopy save RAM (bus.h)
#endif
const uint8_t *um_rom;
uint32_t um_rom_size;
const uint8_t *um_rombank[256];

long um_budget;
uint32_t um_hook_pc;
unsigned long um_frame;
void (*um_on_frame)(unsigned long frame);

static uint32_t pc_now;
static unsigned long frames_left;
unsigned long um_stat_dispatch;
unsigned long um_stat_cache_miss;   // host: PC lookups the cache did not hold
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
#define CACHE_SIZE 1024u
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

void um_reset(const uint8_t *rom, uint32_t size)
{
	um_rom = rom;
	um_rom_size = size;
	{
		unsigned i;

		for (i = 0; i < CACHE_SIZE; ++i)
			cache[i].pc = 0xFFFFFFFFu;
	}
	{
		unsigned b;

		for (b = 0; b < 256; ++b)
			um_rombank[b] = (b & 0x40) ? 0 : rom + ((((b & 0x3Fu) << 15)) & UM_ROM_MASK);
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
			um_hook_pc = ((uint32_t) cpu.pb << 16) | pc16;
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
	return frames_left ? 1 : 2;
}

uint32_t um_run_frames(unsigned long frames)
{
	// r is what the last chunk returned: a direct block, a PC, or a PC with
	// exit bits. Frames end only in the frame hook, which returns a PC, so
	// r is a PC whenever the loop ends.
	uint32_t r = pc_now;

	frames_left = frames;
	while (frames_left) {
		uint32_t chunk, e;

		if (r & UM_DIRECT_BIT) {
			chunk = (r >> 16) & 0x7FFFu;
			e = r & 0xFFFFu;
		} else if (!(r & UM_EXIT_MASK)) {
			uint32_t a = r & 0x7FFFFFu;
			um_cache_t *h = &cache[(a ^ (a >> 11)) & (CACHE_SIZE - 1u)];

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
					r |= UM_EXIT_MISS;   // no block here: the interpreter steps it
					continue;
				}
				h->fn = um_chunks[b->chunk].fn;
				h->chunk = b->chunk;
				h->e = b->e;
			}
			chunk = h->chunk;
			if (chunk == NO_BLOCK) {
				r |= UM_EXIT_MISS;
				continue;
			}
			e = h->e;
		} else if ((r & UM_EXIT_MASK) == UM_EXIT_MISS) {
			UM_PROF_SET(UM_PROF_INTERP);
			r = um_interp_step(r & 0xFFFFFF);
			UM_PROF_SET(UM_PROF_LOOP);
			if (r & UM_EXIT_MASK) {
				pc_now = r & 0xFFFFFF;
				return r;
			}
			continue;
		} else {
			pc_now = r & 0xFFFFFF;
			UM_PROF_SET(0);
			return r;
		}
#ifdef UM_HOST
		um_budget = 5000000;
		++um_stat_dispatch;
		last_chunk = chunk;
		last_e = e;
#endif
		UM_PROF_SET((uint16_t) (1 + chunk));
		r = um_chunks[chunk].fn(e);
		UM_PROF_SET(UM_PROF_LOOP);
	}
	pc_now = r;
	UM_PROF_SET(0);
	return 0;
}
