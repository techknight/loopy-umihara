// Umihara Kawase for the Casio Loopy
// Copyright (C) 2026 Derek Quenneville
// SPDX-License-Identifier: GPL-2.0-or-later
//
// A one-instruction 65816 interpreter, for the rare PC the translated code
// has no block for (an address reached through data or a pushed return
// address that neither the static trace nor the census entries cover).
// run.c steps it until the PC is a block again. It uses the same semantics
// as the translation (snes/cpu.h), so the result is the same either way.

#ifndef UM_SNES_INTERP_H
#define UM_SNES_INTERP_H

#include <stdint.h>

// Execute the instruction at `pc` (24-bit). Returns the next PC, or the PC
// ORed with UM_EXIT_TRAP for BRK/COP/STP/WAI.
uint32_t um_interp_step(uint32_t pc);

extern unsigned long um_interp_count;

#endif
