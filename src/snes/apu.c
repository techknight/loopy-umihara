// Umihara Kawase for the Casio Loopy
// Copyright (C) 2026 Derek Quenneville
// SPDX-License-Identifier: GPL-2.0-or-later
//
// Replacement for the game's sound-CPU interface (see apu.h). Every rule
// here is from docs/audio-port.md, which cites the SPC700 driver's code
// (SPC addresses `$xxxx`) and the 65816 routines in bank $9D.

#include "snes/apu.h"
#include "snes/bus.h"
#include "um_audio.h"

typedef struct {
	uint8_t active, voices;
	uint16_t tempo;          // 8.8
	uint16_t acc;
	uint16_t step;
	uint8_t slide_n, slide_target;
	uint16_t slide_slope;
	uint16_t gvol;           // 8.8 (music)
	uint8_t fade_n, fade_target;
	uint16_t fade_slope;
	const um_spc_group_t *snd;
	uint8_t busy_bit;
} group_t;

static group_t ge, gm;
static uint8_t status;       // $14
static uint8_t saved_vol;    // $1F
static uint8_t saved_tempo;  // $20

// $1798: the signed 8.8 step of an 8-bit difference over n steps.
static uint16_t Slope(int diff, unsigned n)
{
	int neg = diff < 0;
	unsigned a = (unsigned) (neg ? -diff : diff) & 0xFF;
	unsigned q, r, frac;
	uint16_t v;

	if (n) {
		q = a / n;
		r = a % n;
		frac = (r * 256u) / n;
	} else {
		q = 0xFF;
		frac = 0xFF;
	}
	v = (uint16_t) (((q & 0xFF) << 8) | (frac & 0xFF));
	return neg ? (uint16_t) (0x10000u - v) : v;
}

static void Wr16(uint16_t addr, uint16_t v)
{
	um_wram[addr] = (uint8_t) v;
	um_wram[addr + 1] = (uint8_t) (v >> 8);
}

// --- platform hooks --------------------------------------------------------

// Commands arrive from the main line while the cartridge's timer interrupt
// steps the model: the platform masks that interrupt around them.
__attribute__((weak)) void um_snd_lock(void) {}
__attribute__((weak)) void um_snd_unlock(void) {}
__attribute__((weak)) void um_snd_reset(void) {}
__attribute__((weak)) void um_snd_effect(unsigned n) { (void) n; }
__attribute__((weak)) void um_snd_song(unsigned n) { (void) n; }
__attribute__((weak)) void um_snd_stop_all(void) {}
__attribute__((weak)) void um_snd_fade(unsigned steps, unsigned tempo) { (void) steps; (void) tempo; }
__attribute__((weak)) void um_snd_thin(unsigned on) { (void) on; }

// The last command handed over, and the frame ($0200, INC every NMI at
// 80:81BE) it came in: decision A8, in Command().
static uint8_t last_cmd, last_frame;

// --- the status model --------------------------------------------------------

UM_RAMFN static void GroupStep(group_t *g, int music)
{
	if (!g->active)
		return;
	g->acc = (uint16_t) (g->acc + (g->tempo >> 8));
	if (g->acc < 256)
		return;
	g->acc = (uint16_t) (g->acc - 256);
	++g->step;
	// $0801
	if (g->voices && g->snd && g->snd->stop_step && g->step == g->snd->stop_step)
		g->voices = 0;
	if (!g->voices) {
		g->active = 0;                                   // $125E
	} else if (g->snd) {
		unsigned k;

		for (k = 0; k < g->snd->n_tempo_ev; ++k) {
			const um_tempo_ev_t *t = &g->snd->tempo_ev[k];

			if (t->step != g->step)
				continue;
			if (t->op == 0xFA) {
				g->tempo = (uint16_t) (t->a << 8);
				g->slide_n = 0;
			} else if (t->op == 0xF9) {
				g->slide_n = t->a;
				g->slide_target = t->b;
				g->slide_slope = Slope((int) t->b - (int) (g->tempo >> 8), t->a);
			}
		}
		if (g->snd->busy_step && g->step == g->snd->busy_step)
			status &= (uint8_t) ~g->busy_bit;            // $0BD4
		if (g->snd->loop_to && g->step == g->snd->loop_to)
			g->step = g->snd->loop_from;
	}
	// $1585
	if (g->slide_n) {
		g->tempo = (uint16_t) (g->tempo + g->slide_slope);
		if (--g->slide_n == 0)
			g->tempo = (uint16_t) (g->slide_target << 8);
	}
	if (music) {
		if (g->fade_n) {
			g->gvol = (uint16_t) (g->gvol + g->fade_slope);
			if (--g->fade_n == 0) {
				status = 0;                              // $15E4
				g->gvol = (uint16_t) (g->fade_target << 8);
			}
		}
		if ((g->gvol >> 8) == 0)
			g->voices = 0;                               // $1611
	}
}

UM_ONCHIP_FN void um_apu_tick(void)
{
	GroupStep(&ge, 0);   // effects first, then music ($07BE-$07F6)
	GroupStep(&gm, 1);
}

// Host: a video frame (16.639 ms) is 8.32 of the driver's 2 ms ticks.
void um_apu_frame(void)
{
	static uint32_t phase;

	phase += 16639u;
	while (phase >= 2000u) {
		phase -= 2000u;
		um_apu_tick();
	}
}

UM_ONCHIP_FN uint8_t um_apu_status(void)
{
#ifdef UM_HOST
	// No timer on the host: the fade wait at 80:892F polls bit 2, and each
	// poll lets the model run a tick (docs/audio-port.md "Timing").
	if (status & 0x04)
		um_apu_tick();
#endif
	return status;
}

// --- 9D:8000 / 9D:8004 -----------------------------------------------------------

void um_apu_reset(void)
{
	unsigned a;

	// 9D:801A clears $1840-$19FF; 9D:80CD sets $1960 = $1860 = $4800.
	for (a = 0x1840; a <= 0x19FF; ++a)
		um_wram[a] = 0;
	Wr16(0x1960, 0x4800);
	Wr16(0x1860, 0x4800);
	um_snd_lock();
	status = 0;
	last_cmd = 0;
	ge = (group_t) { 0 };
	gm = (group_t) { 0 };
	ge.busy_bit = 0x01;
	gm.busy_bit = 0x02;
	um_snd_reset();
	um_snd_unlock();
}

static void Command(uint8_t cmd, uint8_t par)
{
	switch (cmd) {
	case 1:
		if (par > UM_SFX_COUNT)
			break;
		// $0E3D: end the playing effect; $12BF group reset; header.
		ge.active = 1;
		ge.voices = 1;
		ge.step = 0;
		ge.snd = &um_sfx_spc[par];
		ge.tempo = (uint16_t) (ge.snd->tempo << 8);
		ge.slide_n = 0;
		ge.fade_n = 0;
		status |= 0x01;
		um_snd_effect(par);
		break;
	case 2:
		if (par == um_wram[0x1906])
			break;                                   // 9D:8133
		um_wram[0x1906] = par;                           // 9D:8135
		// $0F74, $0EC1, $12BF
		status = 0x02;
		gm.active = 1;
		gm.voices = 1;
		gm.step = 0;
		gm.snd = &um_song_spc[(par >= 1 && par <= UM_SONG_COUNT) ? par : 0];
		gm.tempo = (uint16_t) (gm.snd->tempo << 8);
		gm.gvol = 0xFF00;
		gm.fade_n = 0;
		gm.slide_n = 0;
		ge.voices = 0;
		um_snd_song(par);
		break;
	case 3:
		// $0F74, $1281: all voices off; the active flags stay.
		status = 0;
		gm.voices = 0;
		ge.voices = 0;
		um_snd_stop_all();
		break;
	case 4: {
		// Decision A8 (docs/audio.md "Open questions"): 9D:817C takes any
		// $2140 equal to the command number, and the driver rewrites its
		// echo only once a pass of its main loop ($0E3A). A command 4 in the
		// same frame as a command 4 before it finds that echo still 4: the
		// 65816 side runs its handler and zeroes the ports (9D:818C), and the
		// driver never sees the command. Mesen lost it both times it came up
		// (the title set-up's 4/9 or 4/10, 80:EC10, then 80:8907's fade 4/1,
		// 80:EC16), so the title song starts at once; so does the port's.
		int heard = !(last_cmd == 4 && last_frame == um_wram[0x0200]);

		switch (par) {
		case 1: case 2: case 3: {
			static const uint8_t steps[4] = { 0, 16, 64, 127 };

			um_wram[0x1906] = 0;                     // 9D:81B1
			if (!heard)
				break;
			gm.fade_n = steps[par];
			gm.fade_target = 0;
			gm.fade_slope = Slope(0 - (int) (gm.gvol >> 8), steps[par]);
			status |= 0x04;
			if (gm.active)
				um_snd_fade(steps[par], gm.tempo >> 8);
			break;
		}
		case 4:
			if (!heard)
				break;
			saved_vol = (uint8_t) (gm.gvol >> 8);
			gm.fade_n = 5;
			gm.fade_target = (uint8_t) (saved_vol >> 1);
			gm.fade_slope = Slope((int) gm.fade_target - (int) (gm.gvol >> 8), 5);
			status |= 0x04;
			um_snd_thin(1);   // the pause's half volume (80:EAE1), decision A4
			break;
		case 5:
			if (!heard)
				break;
			gm.fade_n = 5;
			gm.fade_target = saved_vol;
			gm.fade_slope = Slope((int) gm.fade_target - (int) (gm.gvol >> 8), 5);
			status |= 0x04;
			um_snd_thin(0);   // back to full (80:EB2D)
			break;
		case 6: case 7: {
			uint8_t t = (uint8_t) (gm.tempo >> 8);

			if (!heard)
				break;
			saved_tempo = t;
			gm.slide_n = 16;
			gm.slide_target = (par == 6) ? (uint8_t) (t << 1) : (uint8_t) (t >> 1);
			gm.slide_slope = Slope((int) gm.slide_target - (int) t, 16);
			break;
		}
		case 8:
			if (!heard)
				break;
			gm.slide_n = 16;
			gm.slide_target = saved_tempo;
			gm.slide_slope = Slope((int) saved_tempo - (int) (gm.tempo >> 8), 16);
			break;
		case 9:
			um_wram[0x1908] = 0;                     // 9D:81B5
			break;
		case 10:
			um_wram[0x1908] = 1;                     // 9D:81B9
			break;
		default:
			break;
		}
		break;
	}
	default:
		break;
	}
}

void um_apu_command(void)
{
	uint8_t cmd = um_wram[0x1900];
	uint8_t par = um_wram[0x1902];

	if (cmd != 0) {
		um_wram[0x190A] = cmd;                           // 9D:80F5
		um_snd_lock();
		Command(cmd, par);
		um_snd_unlock();
		last_cmd = cmd;
		last_frame = um_wram[0x0200];
	}
	um_wram[0x1900] = 0;                                     // 9D:811B
	um_wram[0x1902] = 0;                                     // 9D:811D
}
