// Umihara Kawase for the Casio Loopy
// SPDX-License-Identifier: GPL-2.0-or-later
//
// Reset, dispatch and the frame hook for the translated game code.

#include <string.h>

#include "snes/bus.h"
#include "snes/cpu.h"
#include "snes/interp.h"
#include "snes/io.h"
#include "snes/run.h"
#include "recomp.h"

um_cpu_t cpu;
uint8_t um_wram[UM_WRAM_SIZE];
uint8_t um_sram[UM_SRAM_SIZE];
const uint8_t *um_rom;
uint32_t um_rom_size;

long um_budget;
uint32_t um_hook_pc;
unsigned long um_frame;
void (*um_on_frame)(unsigned long frame);

static uint32_t pc_now;
static unsigned long frames_left;
unsigned long um_stat_dispatch;

static const um_chunk_t *FindChunk(uint32_t pc)
{
	uint32_t a = pc & 0x7FFFFF;
	int lo = 0, hi = UM_NCHUNKS - 1;

	while (lo <= hi) {
		int mid = (lo + hi) / 2;

		if (a < um_chunks[mid].first)
			hi = mid - 1;
		else if (a > um_chunks[mid].last)
			lo = mid + 1;
		else
			return &um_chunks[mid];
	}
	return 0;
}

void um_reset(const uint8_t *rom, uint32_t size)
{
	um_rom = rom;
	um_rom_size = size;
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
	frames_left = frames;
	while (frames_left) {
		const um_chunk_t *c = FindChunk(pc_now);
		uint32_t r;

		cpu.pb = (uint8_t) (pc_now >> 16);
		um_budget = 5000000;
		++um_stat_dispatch;
		// No chunk, or the chunk has no block here: step instructions in the
		// interpreter until the PC is a block again (interp.h).
		r = c ? c->fn(pc_now) : (pc_now | UM_EXIT_MISS);
		if ((r & UM_EXIT_MASK) == UM_EXIT_MISS) {
			const um_chunk_t *c2 = FindChunk(r & 0xFFFFFF);

			if (c2 && c2 != c) {
				pc_now = r & 0xFFFFFF;
				continue;
			}
			r = um_interp_step(r & 0xFFFFFF);
			if (r & UM_EXIT_MASK) {
				pc_now = r & 0xFFFFFF;
				return r;
			}
			pc_now = r;
			continue;
		}
		if (r & UM_EXIT_MASK) {
			pc_now = r & 0xFFFFFF;
			return r;
		}
		pc_now = r;
	}
	return 0;
}
