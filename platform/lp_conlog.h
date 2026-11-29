// Umihara Kawase for the Casio Loopy
// Copyright (C) 2026 Derek Quenneville
// SPDX-License-Identifier: GPL-2.0-or-later
//
// The console speed log (CONLOG=1, platform/lp_conlog.c).

#ifndef LP_CONLOG_H
#define LP_CONLOG_H

#include <stdint.h>

#ifdef LP_CONLOG
void LP_ConLogInit(void);
// The main loop's phases of this frame, in LP_ClockFine() counts.
void LP_ConLogPhases(uint32_t core, uint32_t video);
// Around bios_vsync() in LP_VideoFlip, and at its end.
void LP_ConLogVsyncCall(void);
void LP_ConLogVsyncReturn(void);
void LP_ConLogFlipEnd(void);
// PIPELINE=1: once a game frame, with the blanks seen so far
// (LP_VideoFields); there is no vsync wait to time.
void LP_ConLogPipeFrame(uint32_t fields_total);
#else
#define LP_ConLogPipeFrame(fields) ((void) 0)
#define LP_ConLogInit() ((void) 0)
#define LP_ConLogPhases(core, video) ((void) 0)
#define LP_ConLogVsyncCall() ((void) 0)
#define LP_ConLogVsyncReturn() ((void) 0)
#define LP_ConLogFlipEnd() ((void) 0)
#endif

#endif
