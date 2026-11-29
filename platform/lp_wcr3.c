// Umihara Kawase for the Casio Loopy
// Copyright (C) 2026 Derek Quenneville
// SPDX-License-Identifier: GPL-2.0-or-later
//
// The cartridge's wait states: the game runs it at one long wait state
// (LP_CartWaitInit), and WCR3TEST=1 builds the test that showed it works.
//
// Nearly all of the game runs from the cartridge, and fetching it is the
// largest share of the console's cycles. At one wait state the game code
// costs about a quarter less (the console-priced emulator), and the
// owner's two Floopy Drives, from different manufacturing batches, both
// passed the test below and ran the game at that setting for six minutes
// without a fault (2026-11-15). CARTWAIT=2 builds keep the BIOS's setting,
// for a cartridge that cannot keep up.
//
// The BIOS sets WCR3 (0x05FFFFA6) to 0xA800 once, at reset (bios.bin
// 0x482-0x486, from its table at 0x4A4), and nothing writes it again. In
// the SH7032/7034 hardware manual's layout (section 8.2.4), which the
// BIOS's values and the console's measured 3-cycle cartridge access both
// fit: bit 15 WPU (WAIT pin pull-up), bits 14-13 A02LW (long waits for
// areas 0 and 2, the BIOS ROM and save RAM) and bits 12-11 A6LW (area 6,
// the cartridge ROM), each 00 = 1, 01 = 2, 10 = 3, 11 = 4 states. With
// WCR1's RW6 clear, a cartridge read is one state plus the long waits:
// 0xA800 makes it three, and 0xA000 -- A6LW alone cleared -- two, the
// fewest the chip allows.
//
// The test, before the game starts:
//   1. a checksum of the whole ROM image read as data by code in work RAM,
//      and the same by code in the cartridge (every instruction fetched
//      from it too), both at the BIOS's setting: the reference, and the
//      time each takes;
//   2. WCR3 to 0xA000 (from work RAM), then the data checksum eight times
//      and the cartridge-code one four times, each against the reference;
//   3. on any mismatch, WCR3 back to the BIOS's 0xA800.
// The screen shows it (top half the data passes, bottom half the
// cartridge-code passes: grey running, green passed, red failed, blue
// unchanged because WCR3 did not read 0xA800 -- LoopyMSE reads 0), holds
// the result three seconds, then the game starts with WCR3 as it was left,
// and a CONLOG=1 build logs its speed as usual.
//
// The report, big-endian, in save RAM after the console log's last record
// (platform/lp_conlog.c; tools/conlog.py prints it):
//   0x17E4  'W' '3' 'T' '1'
//   0x17E8  u16 WCR3 as the BIOS left it
//   0x17EA  u16 WCR3 read back after the change (= the above if unchanged)
//   0x17EC  u32 the reference checksum
//   0x17F0  u16 one data pass at the BIOS's setting, tenths of a ms
//   0x17F2  u16 one data pass at the test setting
//   0x17F4  u16 one cartridge-code pass at the BIOS's setting
//   0x17F6  u16 one cartridge-code pass at the test setting
//   0x17F8  u8  data passes that differed (of 8)
//   0x17F9  u8  cartridge-code passes that differed (of 4)
//   0x17FA  u8  stage reached (see Stage below)
//   0x17FB  u8  flags: 1 unchanged (WCR3 did not read 0xA800), 2 put back
//               after a failure, 4 the two code paths disagreed at the
//               BIOS's setting
//   0x17FC  u16 WCR3 at the console log's latest record
// A stage short of 8 with the screen frozen is the test hanging there.

#include <stdint.h>
#include <string.h>

#include "loopy.h"

#include "lp_clock.h"
#include "lp_platform.h"
#include "lp_video.h"
#include "lp_wcr3.h"

#define WCR3          (*(volatile uint16_t *) 0x05FFFFA6ul)
#define WCR3_BIOS     0xA800u
#define WCR3_ONE_WAIT 0xA000u

// Written from work RAM, so no cartridge fetch straddles the change.
LP_RAMLEAF __attribute__((unused)) static uint16_t SetWcr3(uint16_t v)
{
	WCR3 = v;
	return WCR3;
}

void LP_CartWaitInit(void)
{
#if !defined(LP_CARTWAIT_BIOS) && !defined(LP_WCR3TEST)
	// Only over the BIOS's own value: anything else is a setting this
	// code does not know, and is left alone (LoopyMSE reads 0 here).
	if (WCR3 == WCR3_BIOS)
		SetWcr3(WCR3_ONE_WAIT);
#endif
}

#ifdef LP_WCR3TEST

#define ROM_START     ((const uint32_t *) 0x0E000000ul)
#define REPORT        ((uint8_t *) 0x020017E4ul)
#define DATA_PASSES   8u
#define FETCH_PASSES  4u
#define HOLD_FIELDS   180u

enum Stage {
	ST_START = 1,
	ST_DATA_BIOS,     // the data reference taken
	ST_FETCH_BIOS,    // the cartridge-code reference taken
	ST_SWITCHED,      // WCR3 written (or left alone)
	ST_DATA_TEST,     // the data passes done
	ST_FETCH_RUNNING, // the cartridge-code passes started
	ST_FETCH_TEST,    // the cartridge-code passes done
	ST_GAME,          // the game started
};

enum { C_BACK = 8, C_RUN, C_PASS, C_FAIL, C_SAME };

// The image's end (tools/loopy.ld).
extern const uint8_t even_padded[];

// One checksum, twice: code in work RAM reads the cartridge as data only;
// code in the cartridge also fetches each of its instructions from it.
// noipa, or the compiler may fold the two into one.
LP_RAMLEAF __attribute__((noipa))
static uint32_t SumRam(const uint32_t *p, const uint32_t *end)
{
	uint32_t s = 0x2B992DDFu;

	while (p < end) {
		s = (s << 1) | (s >> 31);
		s += *p++;
	}
	return s;
}

__attribute__((noinline, noipa))
static uint32_t SumRom(const uint32_t *p, const uint32_t *end)
{
	uint32_t s = 0x2B992DDFu;

	while (p < end) {
		s = (s << 1) | (s >> 31);
		s += *p++;
	}
	return s;
}

static void Put32(uint8_t *p, uint32_t v)
{
	p[0] = (uint8_t) (v >> 24);
	p[1] = (uint8_t) (v >> 16);
	p[2] = (uint8_t) (v >> 8);
	p[3] = (uint8_t) v;
}

static void Put16(uint8_t *p, uint16_t v)
{
	p[0] = (uint8_t) (v >> 8);
	p[1] = (uint8_t) v;
}

static uint16_t Tenths(uint32_t counts)
{
	counts /= LP_CLOCK_FINE_HZ / 10000u;
	return (uint16_t) (counts > 0xFFFFu ? 0xFFFFu : counts);
}

static void Box(int y, int h, uint8_t c)
{
	memset(LP_Fb() + y * LP_FB_W, c, (size_t) (h * LP_FB_W));
	LP_FbTouch(0, y, LP_FB_W, h);
}

static void Show(uint8_t top, uint8_t bottom)
{
	LP_FbClear();
	Box(0, LP_FB_H, C_BACK);
	Box(16, 88, top);
	Box(120, 88, bottom);
	LP_VideoPresent();
}

void LP_Wcr3Note(void)
{
	Put16(REPORT + 0x18, WCR3);
}

void LP_Wcr3Test(void)
{
	uint8_t *r = REPORT;
	const uint32_t *end = (const uint32_t *) ((uintptr_t) even_padded & ~(uintptr_t) 3);
	uint32_t ref, ref_rom, t;
	uint16_t start, now;
	uint8_t data_fail = 0, fetch_fail = 0, flags = 0, top, bottom;
	unsigned i;

	LP_PalSet(C_BACK, RGB555(3, 3, 5));
	LP_PalSet(C_RUN, RGB555(14, 14, 14));
	LP_PalSet(C_PASS, RGB555(4, 26, 6));
	LP_PalSet(C_FAIL, RGB555(30, 3, 3));
	LP_PalSet(C_SAME, RGB555(4, 10, 30));
	for (i = 0; i < 28; ++i)
		r[i] = 0;
	r[0] = 'W'; r[1] = '3'; r[2] = 'T'; r[3] = '1';
	r[22] = ST_START;
	Show(C_RUN, C_RUN);
	Show(C_RUN, C_RUN);

	// 1. The references, at the BIOS's setting.
	start = WCR3;
	Put16(r + 4, start);
	t = LP_ClockFine();
	ref = SumRam(ROM_START, end);
	Put16(r + 12, Tenths(LP_ClockFine() - t));
	Put32(r + 8, ref);
	r[22] = ST_DATA_BIOS;
	t = LP_ClockFine();
	ref_rom = SumRom(ROM_START, end);
	Put16(r + 16, Tenths(LP_ClockFine() - t));
	if (ref_rom != ref)
		flags |= 4;
	r[22] = ST_FETCH_BIOS;

	// 2. One long wait state on the cartridge, and the passes.
	if (start == WCR3_BIOS) {
		now = SetWcr3(WCR3_ONE_WAIT);
	} else {
		now = start;
		flags |= 1;
	}
	Put16(r + 6, now);
	r[22] = ST_SWITCHED;
	r[23] = flags;
	for (i = 0; i < DATA_PASSES; ++i) {
		uint32_t s;

		t = LP_ClockFine();
		s = SumRam(ROM_START, end);
		if (i == 0)
			Put16(r + 14, Tenths(LP_ClockFine() - t));
		if (s != ref)
			++data_fail;
	}
	r[20] = data_fail;
	r[22] = ST_DATA_TEST;
	top = (flags & 1) ? C_SAME : data_fail ? C_FAIL : C_PASS;
	Show(top, C_RUN);
	Show(top, C_RUN);
	r[22] = ST_FETCH_RUNNING;
	for (i = 0; i < FETCH_PASSES; ++i) {
		uint32_t s;

		t = LP_ClockFine();
		s = SumRom(ROM_START, end);
		if (i == 0)
			Put16(r + 18, Tenths(LP_ClockFine() - t));
		if (s != ref)
			++fetch_fail;
	}
	r[21] = fetch_fail;
	r[22] = ST_FETCH_TEST;
	bottom = (flags & 1) ? C_SAME : fetch_fail ? C_FAIL : C_PASS;

	// 3. Anything wrong: the BIOS's setting back for the game.
	if ((data_fail || fetch_fail) && !(flags & 1)) {
		SetWcr3(WCR3_BIOS);
		flags |= 2;
	}
	r[23] = flags;
	LP_Wcr3Note();
	for (i = 0; i < HOLD_FIELDS; ++i)
		Show(top, bottom);
	r[22] = ST_GAME;
}

#endif
