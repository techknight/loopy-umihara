// Shanghai: Triple Threat for the Casio Loopy
// Copyright (C) 2026 Derek Quenneville
// SPDX-License-Identifier: GPL-2.0-or-later
//
// Sound backend: thin glue over the sound library (lps_*).
//
// The library owns the synth (channel plan, MIDI queue, sequencer, effects);
// this file only brings it up and feeds it time. The clock is ours, not the
// library's: LP_ClockISR already runs at 500 Hz for input sampling, so the
// library is configured with use_internal_clock = 0 and LP_SoundTick() hands
// it the elapsed 2 ms from there.
//
// The music and effects will be the disc's own, decoded from the Saturn
// sound driver's sequence bank at build time (M6). Until
// then the plan is the library's default: music on channels 0 and 3,
// effects on 1 and 2.
//

#include "lp_platform.h"
#include "lp_clock.h"
#include "lp_input.h"

#include "lps.h"
#if __has_include("sh_audio.h")
#include "sh_audio.h"
#endif

static uint8_t sound_up;

void LP_SoundInit(void)
{
	lps_config_t cfg = LPS_CONFIG_DEFAULT;

	cfg.use_internal_clock = 0;
#ifdef SH_HAVE_AUDIO
	// The bake's plan: music on the channels its mask
	// names, effects on theirs.
	cfg.plan = LPS_PLAN_CUSTOM;
	cfg.music_chmask = SH_AUDIO_MUSIC_MASK;
	cfg.sfx_chmask = SH_AUDIO_SFX_MASK;
#endif

	if (LPS_Init(&cfg) == LPS_OK)
		sound_up = 1;
}

// Called from LP_ClockISR every 2 ms tick. Must stay O(1); the library's
// tick drains at most one MIDI byte and steps the sequencer.
void LP_SoundTick(void)
{
	if (sound_up)
		LPS_Tick(LP_CLOCK_TICK_MS);
}

int LP_SoundUp(void)
{
	return sound_up;
}
