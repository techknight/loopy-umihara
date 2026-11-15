// Shanghai: Triple Threat for the Casio Loopy
// Copyright (C) 2026 Derek Quenneville
// SPDX-License-Identifier: GPL-2.0-or-later
//
// Free-running millisecond clock for the Casio Loopy build.
//

#ifndef __LP_CLOCK_H__
#define __LP_CLOCK_H__

#include <stdint.h>

// Start the hardware clock. Safe to call more than once.
void LP_ClockInit(void);

// Milliseconds since LP_ClockInit(). Counts real elapsed time whatever the
// CPU is doing, which is the whole point -- see lp_clock.c.
uint32_t LP_ClockMS(void);

// Raw compare-match ticks since LP_ClockInit(), in LP_CLOCK_TICK_MS units.
// LP_ClockMS() is this scaled; the unscaled count exists for the profiler,
// which accumulates deltas across many frames and only divides at the end.
uint32_t LP_ClockTicks(void);

// The same clock under the tick: ticks times the counts in a tick plus
// the live counter, in counts of F_CPU/8 (LP_CLOCK_FINE_HZ). For the
// console log (CONLOG=1, platform/lp_conlog.c): the 2 ms tick alone is
// aliased against the 16.7 ms field. Stock LoopyMSE has no 16-bit TCNT
// read (a release build reads 0, so this is the tick there);
// G:\LoopyUmihara\loopymse-prof reads it.
#define LP_CLOCK_FINE_HZ (F_CPU / 8)
uint32_t LP_ClockFine(void);

// Duration of one tick. Deliberately exposed rather than assumed: this is the
// resolution of every measurement taken through LP_ClockTicks().
#define LP_CLOCK_TICK_MS 2

// ITU4 compare-match handler. Referenced by the vector table in boot/.
void LP_ClockISR(void);

#endif
