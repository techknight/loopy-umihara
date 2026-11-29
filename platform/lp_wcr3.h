// Umihara Kawase for the Casio Loopy
// Copyright (C) 2026 Derek Quenneville
// SPDX-License-Identifier: GPL-2.0-or-later
//
// The cartridge's wait states (platform/lp_wcr3.c).

#ifndef LP_WCR3_H
#define LP_WCR3_H

// One long wait state on the cartridge (WCR3 0xA800 -> 0xA000), at boot.
// Nothing in a CARTWAIT=2 build, or in a WCR3TEST=1 one (the test sets it).
void LP_CartWaitInit(void);

#ifdef LP_WCR3TEST
// Before the game: check the cartridge at one long wait state, keep that
// setting if it passed, and show the result.
void LP_Wcr3Test(void);
// WCR3 as it stands, into the report (each console-log record).
void LP_Wcr3Note(void);
#endif

#endif
