// Umihara Kawase for the Casio Loopy
// Copyright (C) 2026 Derek Quenneville
// SPDX-License-Identifier: GPL-2.0-or-later
//
// The game's random number generator (81:D361).

#ifndef UM_RNG_H
#define UM_RNG_H

#include <stdint.h>

// One draw: advances the 16-bit state ($023E) and returns the new state,
// which is also the value the routine leaves in A.
uint16_t um_rng_next(uint16_t *state);

#endif
