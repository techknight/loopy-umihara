// Umihara Kawase for the Casio Loopy
// Copyright (C) 2026 Derek Quenneville
// SPDX-License-Identifier: GPL-2.0-or-later
//
// 81:D361 -- the random number generator, instruction by instruction.
// Decimal mode is never set around it, so ADC is binary.
//
//   81:D363 LDA $023E
//   81:D366 CLC
//   81:D367 ADC #$8765
//   81:D36A ROL
//   81:D36B XBA
//   81:D36C EOR #$BCDE
//   81:D36F ROR
//   81:D370 ROR
//   81:D371 ADC #$1969
//   81:D374 ROR
//   81:D375 ADC $023E
//   81:D378 STA $023E

#include "um_rng.h"

uint16_t um_rng_next(uint16_t *state)
{
	uint32_t a;
	unsigned c, nc;
	uint16_t s = *state;

	a = (uint32_t) s + 0x8765u;                       // CLC; ADC #$8765
	c = (unsigned) (a >> 16) & 1u;
	a &= 0xFFFFu;
	nc = (unsigned) (a >> 15) & 1u;                   // ROL
	a = ((a << 1) | c) & 0xFFFFu;
	c = nc;
	a = ((a >> 8) | (a << 8)) & 0xFFFFu;              // XBA
	a ^= 0xBCDEu;                                     // EOR #$BCDE
	nc = (unsigned) a & 1u;                           // ROR
	a = (a >> 1) | ((uint32_t) c << 15);
	c = nc;
	nc = (unsigned) a & 1u;                           // ROR
	a = (a >> 1) | ((uint32_t) c << 15);
	c = nc;
	a = a + 0x1969u + c;                              // ADC #$1969
	c = (unsigned) (a >> 16) & 1u;
	a &= 0xFFFFu;
	nc = (unsigned) a & 1u;                           // ROR
	a = (a >> 1) | ((uint32_t) c << 15);
	c = nc;
	a = (a + s + c) & 0xFFFFu;                        // ADC $023E
	*state = (uint16_t) a;                            // STA $023E
	return (uint16_t) a;
}
