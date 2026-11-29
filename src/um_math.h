// Umihara Kawase for the Casio Loopy
// Copyright (C) 2026 Derek Quenneville
// SPDX-License-Identifier: GPL-2.0-or-later
//
// The SNES arithmetic hardware the game uses in place of software
// multiplication and division (call sites: docs/disasm.md "Arithmetic").
// These are the chip's defined results, not the game's; the game's own
// operand widths and sign handling stay at each call site.

#ifndef UM_MATH_H
#define UM_MATH_H

#include <stdint.h>

// $4202 x $4203 -> $4216/$4217: unsigned 8 x 8.
static inline uint16_t um_mul8(uint8_t a, uint8_t b)
{
	return (uint16_t) ((unsigned) a * (unsigned) b);
}

// $4204/$4205 / $4206 -> quotient $4214/$4215, remainder $4216/$4217:
// unsigned 16 / 8. Division by zero gives quotient $FFFF and the dividend
// as remainder.
static inline void um_div16(uint16_t dividend, uint8_t divisor,
                            uint16_t *quot, uint16_t *rem)
{
	if (divisor == 0) {
		*quot = 0xFFFF;
		*rem = dividend;
		return;
	}
	*quot = (uint16_t) (dividend / divisor);
	*rem = (uint16_t) (dividend % divisor);
}

// Mode 7 matrix A ($211B, 16-bit signed, written low then high) times the
// signed 8-bit value last written to $211C (or $211B's latched high byte
// when $211C was not written after it) -> $2134-$2136, 24-bit signed.
// Returned sign-extended to 32 bits.
static inline int32_t um_m7mul(int16_t m7a, int8_t m7b)
{
	return (int32_t) m7a * (int32_t) m7b;
}

#endif
