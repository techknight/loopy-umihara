// Umihara Kawase for the Casio Loopy
// Copyright (C) 2026 Derek Quenneville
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
// 82:D02B, the credits' frame, and where it comes back in after its calls
// out: 82:D07E (after the fades) and 82:D0BE (after an upload).
uint32_t um_hand_02D02B(void);
uint32_t um_hand_02D07E(void);
uint32_t um_hand_02D0BE(void);
// 80:EF41, the title's menu: not hand-written, a hook that declines after
// letting B/X take the menu item too (hand.c).
uint32_t um_hand_00EF41(void);
// 82:AB2A and 82:AC85, the REPLAY menus' shell (docs/disasm.md "Replay
// menu"): its start and its teardown, hooks that decline after setting and
// clearing um_replay_menu, which the Loopy pad reads (lp_snespad.c).
uint32_t um_hand_02AB2A(void);
uint32_t um_hand_02AC85(void);
extern int um_replay_menu;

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
