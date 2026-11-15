// Umihara Kawase for the Casio Loopy
// SPDX-License-Identifier: GPL-2.0-or-later
//
// The cartridge wait-state test (WCR3TEST=1, platform/lp_wcr3.c).

#ifndef LP_WCR3_H
#define LP_WCR3_H

#ifdef LP_WCR3TEST
// Before the game: check the cartridge at one long wait state, keep that
// setting if it passed, and show the result.
void LP_Wcr3Test(void);
// WCR3 as it stands, into the report (each console-log record).
void LP_Wcr3Note(void);
#endif

#endif
