// Umihara Kawase for the Casio Loopy
// SPDX-License-Identifier: GPL-2.0-or-later
//
// Hand-written C for the costliest 65816 routines (src/snes/hand.c), called
// by the translated code at the routine's entry (tools/recomp65816.py
// HAND). Each works on `cpu` and memory as the routine does, and returns
// the PC it leaves to, or 0 to leave the routine to the translated code.

#ifndef UM_SNES_HAND_H
#define UM_SNES_HAND_H

#include <stdint.h>

// 81:E811, the sprite builder.
uint32_t um_hand_01E811(void);

// The call the translated code makes (fn, the routine's first and last
// instruction address, banks folded). Host builds check it against the
// interpreter when UM_HAND_CHECK is set (hand.c).
#ifdef UM_HOST
uint32_t um_hand_checked(uint32_t (*fn)(void), uint32_t lo, uint32_t hi, const char *name);
extern unsigned long um_hand_checks, um_hand_mismatches;
#define UM_HAND(fn, lo, hi) um_hand_checked(fn, lo, hi, #fn)
#else
#define UM_HAND(fn, lo, hi) fn()
#endif

#endif
