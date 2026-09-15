// Shanghai: Triple Threat for the Casio Loopy
// Copyright (C) 2026 Derek Quenneville
// SPDX-License-Identifier: GPL-2.0-or-later
//
// Input backend interface. Pad state is sampled at 100 Hz from the ITU1
// interrupt (see lp_clock.c), so presses are seen even while the main loop is
// busy; the XN-110 mouse joins with the input milestone.
//
// Button masks are the template's GAMEPAD_BTN_* constants
// (include/loopy/constants.h).
//

#ifndef __LP_INPUT_H__
#define __LP_INPUT_H__

#include <stdint.h>

void LP_InputInit(void);

#ifdef LP_DEBUG_INPUT
// The sampler's raw view for the on-screen diagnostic (lp_dbginput.c).
typedef struct {
	uint16_t gamepad[3];    // VDP.IO_GAMEPAD as read now
	uint16_t mouse_x, mouse_y;   // the sampler's last raw mouse reads (or a direct read when no mouse is present)
	int mouse_present;
	uint16_t mouse_held, pad_held;
	int32_t mouse_dx, mouse_dy;  // the deltas accumulated since the last call
} lp_input_debug_t;
void LP_InputDebug(lp_input_debug_t *d);
void LP_InputDebugDraw(void);
// The game cursor's state for the same overlay (the scene sets it each frame).
void LP_InputDebugCursor(int x, int y, int state, int enabled, int active, int picking, int dx);
#endif

// Buttons currently down.
uint16_t LP_PadHeld(void);

// Press edges accumulated since the last call; reading clears them.
uint16_t LP_PadEdges(void);

// Pad 2, for versus mode: the same, plus whether anything is plugged in.
uint16_t LP_Pad2Held(void);
uint16_t LP_Pad2Edges(void);
int LP_Pad2Present(void);

// XN-110 mouse (auto-detected; the pad is inert while one is present).
int LP_MousePresent(void);
uint16_t LP_MouseHeld(void);
void LP_MouseTake(int32_t *dx, int32_t *dy, uint16_t *edges);

// Sound bring-up hook, called once at startup (before LP_ClockInit starts
// the tick that drives it).
void LP_SoundInit(void);

#endif
