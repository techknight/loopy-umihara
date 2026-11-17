// Shanghai: Triple Threat for the Casio Loopy
// Copyright (C) 2026 Derek Quenneville
// SPDX-License-Identifier: GPL-2.0-or-later
//
// Free-running millisecond clock, from an SH7021 ITU channel.
//
// Why this exists: the obvious way to keep time on this machine is to count
// vblanks, and that is what this port did originally. It is wrong in a way
// that is easy to miss -- such a clock only advances when something calls
// bios_vsync(), so all the CPU time spent actually drawing a frame is
// invisible to it. The game paces its 10Hz tic against that clock, so every
// tic cost 100ms of waiting *plus* however long the frame took to render,
// and the game ran measurably slower than intended without anything looking
// wrong from the inside. Counting frames against a frame-derived clock always
// reports the expected number.
//
// A hardware counter does not care what the CPU is doing, so it measures the
// render time too.
//
// Channel choice: ITU0 belongs to the BIOS, which drives BGM playback from it
// (bios_isrAutoUpdateBgm sits on its compare-match vector, and sys_bgmRunning()
// tests its start bit), so it is off limits. Channel 1 is used instead.
//
// Channel 1 rather than one of 2-4 because of the interrupt controller: the
// ITU0 and ITU1 priorities share IPRC, while 2-4 live in IPRD. LoopyMSE only
// implements IPRC, so a higher channel cannot be set up under emulation at
// all. Channel 1 works on both.
//
// Why an interrupt rather than polling: at F_CPU/8 = 2MHz the 16-bit counter
// wraps every 32.768ms, and a single frame takes longer than that to draw, so
// a polling loop would sail straight past wraps and lose time -- reintroducing
// the original bug in a subtler form. The counter is instead cleared on
// compare match, and the handler counts those.
//

#include "loopy.h"

#include "lp_clock.h"
#include "lp_platform.h"
#ifdef LP_PIPELINE
#include "lp_video.h"
#endif

// Counter input is F_CPU/8, and the counter is cleared every TICK_COUNTS,
// giving an interrupt every TICK_MS.
//
// The tick is 2ms (inherited from loopy-sopwith, where the sound backend
// forced it down from 10ms). Here it serves two things: the pad and mouse are
// sampled from this interrupt (lp_input.c), and the sound driver is driven
// off it -- LP_SoundTick() hands it the elapsed 2ms instead of the driver
// keeping a clock of its own (lp_sound.c). The sequencer's step
// is the ROM driver's 4ms, so 2ms is the coarsest tick that keeps it exact.
//
// The tick is also the MIDI transmit clock. At 2ms it is comfortably longer
// than the 320us it takes SCI1 to shift a byte out, so the handler can emit
// one byte per tick without ever waiting on TDRE -- which matters because a
// TDRE poll cannot work under emulation (LoopyMSE's SCI reads return 0) and
// has no business inside an interrupt handler anyway.
//
// 500 interrupts a second is around 0.3% of the CPU. The gamepad is
// deliberately left at the 100Hz it was validated at -- see PAD_DIV.
#define CLOCK_HZ     (F_CPU / 8)
#define TICK_MS      LP_CLOCK_TICK_MS
#define TICK_COUNTS  (CLOCK_HZ / (1000 / TICK_MS))

#if TICK_COUNTS > 65535
#error "TICK_COUNTS does not fit in GRA1"
#endif

// Sample the pad on every fifth tick. 10 divides by 2 exactly, so this is the
// same 100Hz the title screen input fix in lp_video.c was tested against, and
// it keeps a VDP register read out of the fast path.
#define PAD_DIV      5

#define ITU1_START   0x02 // TSTR bit 1

#define TCR_CLEAR_ON_GRA 0x20 // CCLR = 01
#define TCR_CLOCK_DIV8   0x03 // CKS  = 11
#define TIER_IMIEA       0x01
#define TSR_IMFA         0x01

static volatile uint32_t clock_ticks; // TICK_MS units since init

__attribute__((interrupt_handler)) LP_RAMFUNC
void LP_ClockISR(void)
{
	static uint8_t pad_div;

	// The flag must be read as 1 before it can be written back as 0.
	(void) ITU_TSR1;
	ITU_TSR1 = (uint8_t) ~TSR_IMFA;

	++clock_ticks;

#ifdef LP_PROFILE
	// Sampling profile of the game core (platform/lp_main.c).
	{
		extern void LP_ProfTick(void);
		extern void LP_ProfBlockTick(void);

		LP_ProfTick();
		LP_ProfBlockTick();   // platform/lp_profblock.c
	}
#endif

	// Feed the MIDI transmitter. Deliberately O(1) with no polling: this
	// handler runs 500 times a second and must never approach TICK_MS.
	// See lp_sound.c.
	LP_SoundTick();

	// Sample the gamepad here too, every fifth tick. This is the only
	// place that keeps running while the main loop is busy redrawing,
	// which is what stops presses being missed during a slow redraw --
	// see lp_video.c.
	if (++pad_div >= PAD_DIV) {
		pad_div = 0;
		LP_PadSample();
	}
#ifdef LP_PIPELINE
	// The staged frame, published in a blank (lp_video.c).
	LP_VideoBlankTick();
#endif
}

void LP_ClockInit(void)
{
	// Hold the channel stopped while it is reprogrammed.
	ITU_TSTR &= (uint8_t) ~ITU1_START;

	ITU_TCR1 = TCR_CLEAR_ON_GRA | TCR_CLOCK_DIV8;
	ITU_GRA1 = (uint16_t) (TICK_COUNTS - 1);

	// TCNT is deliberately not written. The channel is stopped and clears
	// itself on the first compare match, so at worst the very first tick
	// is short. It is also the one register LoopyMSE cannot emulate --
	// it asserts on any 16-bit access -- so touching it would make the
	// emulator unusable for no real benefit.

	(void) ITU_TSR1;
	ITU_TSR1 = (uint8_t) ~TSR_IMFA;
	ITU_TIER1 = TIER_IMIEA;

	clock_ticks = 0;

	// Priority 15, and unmask everything below it, matching what the
	// homebrew template does for the BIOS sound interrupt.
	sys_setInterruptPriority(INT_PRIO_ITU1, 0xF);
	sys_setInterruptMask(0xE);

	ITU_TSTR |= ITU1_START;
}

uint32_t LP_ClockMS(void)
{
	// Resolution is TICK_MS, not 1ms. That is deliberate: reading TCNT for
	// the sub-tick remainder would be more precise, but the game paces
	// itself in 100ms steps, so 2ms is already two orders of magnitude
	// finer than anything that reads this. A single volatile read also
	// avoids having to guard against the handler firing mid-read.
	return clock_ticks * TICK_MS;
}

uint32_t LP_ClockTicks(void)
{
	return clock_ticks;
}

LP_RAMFUNC uint32_t LP_ClockFine(void)
{
	uint32_t t;
	uint16_t c;
	uint8_t pending;

	// A consistent pair, and the compare-match flag: when it is up the
	// counter has wrapped and the handler has not yet counted it. The flag
	// is read on both sides of the counter and the read retried if it came
	// up in between: read only after, a wrap between the counter and the
	// flag added a tick to a count from before it, and the next reading
	// came out earlier than this one (loopy-pbob docs/perf.md, pass 44).
	do {
		t = clock_ticks;
		pending = (uint8_t) (ITU_TSR1 & TSR_IMFA);
		c = ITU_TCNT1;
	} while (t != clock_ticks
	         || pending != (uint8_t) (ITU_TSR1 & TSR_IMFA));
	if (pending)
		++t;
	return t * (uint32_t) TICK_COUNTS + c;
}
