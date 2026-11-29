// Umihara Kawase for the Casio Loopy
// Copyright (C) 2026 Derek Quenneville
// SPDX-License-Identifier: GPL-2.0-or-later
//
// The sound CPU as the translated game sees it (docs/audio-port.md "The
// interface"). The game's own upload and command routines in bank $9D
// (9D:8000, 9D:8004) are replaced by um_apu_reset and um_apu_command: they
// write the work RAM those routines write that anything else could read,
// keep a model of the driver's status byte ($14, read back through $2143),
// and hand the sound to the platform through the um_snd_* callbacks.

#ifndef UM_SNES_APU_H
#define UM_SNES_APU_H

#include <stdint.h>

void um_apu_reset(void);      // 9D:8000
void um_apu_command(void);    // 9D:8004, with $1900 = command, $1902 = parameter
uint8_t um_apu_status(void);  // $2143 (the driver's $14)

// One 2 ms tick of the status model (the driver's timer 0). The cartridge
// calls it from its 500 Hz interrupt; the host advances it per frame.
void um_apu_tick(void);
// Host builds: advance by one video frame's worth of ticks.
void um_apu_frame(void);

// Platform sound (weak no-ops unless the platform provides them).
void um_snd_lock(void);     // mask the timer that calls um_apu_tick
void um_snd_unlock(void);
void um_snd_reset(void);
void um_snd_effect(unsigned n);                 // command 1 n
void um_snd_song(unsigned n);                   // command 2 with a new song (n = 0 or > 10: stop)
void um_snd_stop_all(void);                     // command 3
void um_snd_fade(unsigned steps, unsigned tempo);// command 4, 1-3 (music playing)
void um_snd_thin(unsigned on);                  // command 4, 4 (1) / 5 (0): pause half volume

#endif
