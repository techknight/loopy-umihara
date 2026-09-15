// Umihara Kawase for the Casio Loopy
// SPDX-License-Identifier: GPL-2.0-or-later
//
// Running the translated game code (docs/port-design.md): reset, the block
// dispatcher, and the frame hook at the kernel's wait for the next NMI.

#ifndef UM_SNES_RUN_H
#define UM_SNES_RUN_H

#include <stdint.h>

// Exit codes a chunk ORs onto the 24-bit PC it returns.
#define UM_EXIT_MISS   0x01000000u  // PC is not a block in this chunk
#define UM_EXIT_BUDGET 0x02000000u  // instruction-block budget used up
#define UM_EXIT_TRAP   0x04000000u  // BRK/COP/STP/WAI
#define UM_EXIT_MASK   0xFF000000u
// A chunk's result with this bit set is a block to run next, known when the
// code was generated: chunk number in bits 16-30, block number in 0-15.
// Otherwise the result is a 24-bit PC with the exit bits above.
#define UM_DIRECT_BIT  0x80000000u
#define UM_DIRECT(chunk, block) (UM_DIRECT_BIT | ((uint32_t) (chunk) << 16) | (uint32_t) (block))

extern long um_budget;
extern uint32_t um_hook_pc;

// Frame hook (tools/recomp65816.py HOOKS): at 80:80ED, if the kernel is still
// waiting ($0200 equal to the byte in A), the frame's work is done: the
// host's frame callback runs, then the NMI is taken. Returns 1 with
// um_hook_pc set when the PC changed.
int um_hook_frame(uint16_t pc16);

// Called once per frame at the hook, before the NMI.
extern void (*um_on_frame)(unsigned long frame);

void um_reset(const uint8_t *rom, uint32_t size);

// Run until `frames` frames have ended or something stops the core.
// Returns 0 when the frames ran, else the exit code with the PC.
uint32_t um_run_frames(unsigned long frames);

extern unsigned long um_frame;

// Chunk calls from the run loop (a measure of cross-chunk transfers).
extern unsigned long um_stat_dispatch;

// Sampling profiler markers (see run.c). Compiled in only for profile
// builds (UM_PROFILE); elsewhere the marker writes vanish.
#define UM_PROF_INTERP 0x3FF
#define UM_PROF_LOOP   0x3FE   // the run loop between chunks
#define UM_PROF_PRESENT 0x3FD  // set by the platform while presenting
extern volatile uint16_t um_prof_where;
extern volatile uint8_t um_prof_io;
// The translated block last entered (number from tools/recomp65816.py,
// src/um_gen/blocks.txt), for a finer profile than the chunk.
extern volatile uint16_t um_prof_block;
#ifdef UM_PROFILE
#define UM_PROF_SET(w) (um_prof_where = (uint16_t) (w))
#define UM_PROF_IO(f) (um_prof_io = (uint8_t) (f))
#define UM_PROF_BLOCK(n) (um_prof_block = (uint16_t) (n))
#else
#define UM_PROF_SET(w) ((void) 0)
#define UM_PROF_IO(f) ((void) 0)
#define UM_PROF_BLOCK(n) ((void) 0)
#endif

#endif
