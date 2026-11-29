// Umihara Kawase for the Casio Loopy
// Copyright (C) 2026 Derek Quenneville
// SPDX-License-Identifier: GPL-2.0-or-later
//
// Sound backend: the platform side of the sound-CPU replacement
// (src/snes/apu.c, docs/audio-port.md "The interface"). The translated game
// issues its sound commands; apu.c keeps the status the game reads back and
// calls the um_snd_* functions here, which play the converted songs and
// effects (tools/um_audio.py -> src/um_gen/um_audio.h) on the uPD937 through
// the lps library.
//
// Time: LP_ClockISR runs every 2 ms and calls LP_SoundTick, which steps the
// status model (um_apu_tick, the driver's timer 0), starts effect parts that
// are due, then feeds the library (LPS_Tick). Commands come from the main
// line, so they are applied with that interrupt masked (um_snd_lock).

#include "loopy.h"

#include "lp_platform.h"
#include "lp_clock.h"
#include "lp_input.h"

#include "lps.h"
#include "snes/apu.h"
#include "um_audio.h"

static uint8_t sound_up;

// The effect being played part by part (docs/audio-port.md "Effect glue").
static struct {
	uint8_t on;
	uint8_t first, n, next, loop_part;
	uint16_t t, loop_ms, end_ms;
} chain;

void LP_SoundInit(void)
{
	lps_config_t cfg = LPS_CONFIG_DEFAULT;

	cfg.use_internal_clock = 0;
	cfg.plan = LPS_PLAN_CUSTOM;
	cfg.music_chmask = UM_AUDIO_MUSIC_MASK;
	cfg.sfx_chmask = UM_AUDIO_SFX_MASK;
	if (LPS_Init(&cfg) == LPS_OK) {
		LPS_SfxSetBank(&um_sfx_bank);
		sound_up = 1;
	}
}

int LP_SoundUp(void)
{
	return sound_up;
}

static void ChainTick(void)
{
	if (!chain.on)
		return;
	while (chain.next < chain.first + chain.n && chain.t >= um_sfx_part_ms[chain.next])
		LPS_SfxPlay(chain.next++);
	chain.t = (uint16_t) (chain.t + LP_CLOCK_TICK_MS);
	if (chain.loop_part != 0xFF && chain.t >= chain.end_ms) {
		chain.t = (uint16_t) (chain.t - (chain.end_ms - chain.loop_ms));
		chain.next = (uint8_t) (chain.first + chain.loop_part);
	} else if (chain.next == chain.first + chain.n) {
		chain.on = 0;
	}
}

// Called from LP_ClockISR every 2 ms tick. O(1) apart from the rare part
// start.
LP_RAMFUNC void LP_SoundTick(void)
{
	um_apu_tick();
	if (!sound_up)
		return;
	ChainTick();
	LPS_Tick(LP_CLOCK_TICK_MS);
}

// --- apu.c callbacks -----------------------------------------------------------

#define ITU1_IMIEA 0x01

void um_snd_lock(void)
{
	ITU_TIER1 &= (uint8_t) ~ITU1_IMIEA;
}

void um_snd_unlock(void)
{
	ITU_TIER1 |= ITU1_IMIEA;
}

void um_snd_reset(void)
{
	chain.on = 0;
	if (!sound_up)
		return;
	LPS_MusicStop();
	LPS_SfxSilence();
}

void um_snd_effect(unsigned n)
{
	const um_sfx_t *e;

	if (!sound_up || n > UM_SFX_COUNT)
		return;
	LPS_SfxSilence();                 // $0E3D ends the playing effect
	e = &um_sfx[n];
	chain.on = e->n_parts != 0;
	chain.first = e->first_part;
	chain.n = e->n_parts;
	chain.next = e->first_part;
	chain.loop_part = e->loop_part;
	chain.loop_ms = e->loop_ms;
	chain.end_ms = e->end_ms;
	chain.t = 0;
}

void um_snd_song(unsigned n)
{
	if (!sound_up)
		return;
	LPS_SfxSilence();
	chain.on = 0;
	LPS_MusicPlay(&um_song[(n >= 1 && n <= UM_SONG_COUNT) ? n : 0]);
}

void um_snd_stop_all(void)
{
	if (!sound_up)
		return;
	chain.on = 0;
	LPS_MusicStop();
	LPS_SfxSilence();
}

void um_snd_fade(unsigned steps, unsigned tempo)
{
	if (!sound_up || tempo == 0)
		return;
	LPS_MusicFadeOut((uint16_t) (steps * 512u / tempo));
}

// The pause's half volume: the synth has no volume, so the music thins out
// instead (decision A4, docs/audio-port.md).
void um_snd_thin(unsigned on)
{
	if (!sound_up)
		return;
	LPS_MusicThin((int) on);
}
