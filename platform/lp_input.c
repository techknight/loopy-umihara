// Shanghai: Triple Threat for the Casio Loopy
// Copyright (C) 2026 Derek Quenneville
// SPDX-License-Identifier: GPL-2.0-or-later
//
// Gamepad and XN-110 mouse backend (the pad path from loopy-shamus, the
// mouse layer from loopy-maniac; the mouse is auto-detected and aims in
// fine steps, a declared addition).
//
// Sampled from the ITU1 interrupt rather than the main loop, so a press that
// begins and ends inside a long redraw is still seen.
//
// The raw VDP register is read directly, not biosvar_gamepad: the BIOS
// refreshes its copy only inside bios_vsync(), which has the same staleness
// problem in a different place.
//

#include "loopy.h"

#include "lp_platform.h"
#include "lp_input.h"

// Note the layout READ_GAMEPAD1_RAW unpacks: detect/Start/L/R arrive in bits
// 0-3 of IO_GAMEPAD[0], but A/D/C/B are in bits 8-11 of the same register and
// the d-pad is in IO_GAMEPAD[1]. Masking the register with 0xFF and calling it
// "the buttons" silently drops all four face buttons.
static volatile uint16_t pad_held;
static volatile uint16_t pad_edges;
// Pad 2, for versus mode. The Loopy reports up to four pads; the second
// port is polled the same way and simply reads zero when nothing is in
// it (its detect bit stays clear).
static volatile uint16_t pad2_held;
static volatile uint16_t pad2_edges;
static volatile int pad2_present;

// XN-110 mouse (layer from loopy-maniac's backend). Strictly additive:
// the delta registers are touched only while a mouse reports present --
// an unpatched LoopyMSE has no mouse registers and logs every access.
// The presence bit must hold still for a full hysteresis window before
// it is believed: during a plug/unplug both register images are noise,
// and the flip wipes everything latched on either device.
#define MOUSE_DETECT_HYSTERESIS 8

static volatile int32_t mouse_dx;
static volatile int32_t mouse_dy;
static volatile uint16_t mouse_held;
static volatile uint16_t mouse_edges;
static volatile int mouse_present;
static int mouse_raw_prev;
static int mouse_settle;
#ifdef LP_DEBUG_INPUT
static volatile uint16_t dbg_mouse_x, dbg_mouse_y;
static volatile int32_t dbg_dx, dbg_dy;
#endif

void LP_InputInit(void)
{
	pad_held  = 0;
	pad_edges = 0;
	pad2_held = 0;
	pad2_edges = 0;
	pad2_present = 0;
	mouse_dx = 0;
	mouse_dy = 0;
	mouse_held = 0;
	mouse_edges = 0;
	mouse_present = 0;
	mouse_raw_prev = 0;
	mouse_settle = 0;
}

// Called from LP_ClockISR every fifth 2ms tick, i.e. at 100Hz.
void LP_PadSample(void)
{
	uint16_t now;
	int raw = !!MOUSE_DET;

	if (raw != mouse_raw_prev) {
		mouse_raw_prev = raw;
		mouse_settle = MOUSE_DETECT_HYSTERESIS;
	}
	if (mouse_settle) {
		if (--mouse_settle == 0 && raw != !!mouse_present) {
			mouse_present = raw;
			mouse_dx = 0;
			mouse_dy = 0;
			mouse_held = 0;
			mouse_edges = 0;
			pad_held = 0;
			pad_edges = 0;
			pad2_held = 0;
			pad2_edges = 0;
		}
		return;
	}

	if (mouse_present) {
		// Reading a register clears its counter: exactly one read of
		// each per sample.
		uint16_t x = VDP.IO_MOUSEX;
		uint16_t y = VDP.IO_MOUSEY;
		uint16_t b = MOUSE_BUTTONS(x);

		mouse_edges |= (uint16_t) (b & ~mouse_held);
		mouse_held = b;
		mouse_dx += MOUSE_DELTA(x);
		mouse_dy += MOUSE_DELTA(y);
#ifdef LP_DEBUG_INPUT
		dbg_mouse_x = x;
		dbg_mouse_y = y;
		dbg_dx += MOUSE_DELTA(x);
		dbg_dy += MOUSE_DELTA(y);
#endif
		return;
	}

	now = (uint16_t) READ_GAMEPAD1_RAW;
	pad_edges |= (uint16_t) (now & ~pad_held);
	pad_held   = now;

	pad2_present = DET_GAMEPAD2_RAW;
	now = pad2_present ? (uint16_t) READ_GAMEPAD2_RAW : 0;
	pad2_edges |= (uint16_t) (now & ~pad2_held);
	pad2_held   = now;
}

#ifdef LP_DEBUG_INPUT
void LP_InputDebug(lp_input_debug_t *d)
{
	d->gamepad[0] = VDP.IO_GAMEPAD[0];
	d->gamepad[1] = VDP.IO_GAMEPAD[1];
	d->gamepad[2] = VDP.IO_GAMEPAD[2];
	if (mouse_present) {
		d->mouse_x = dbg_mouse_x;
		d->mouse_y = dbg_mouse_y;
	} else {
		// nobody else reads them without a mouse
		d->mouse_x = VDP.IO_MOUSEX;
		d->mouse_y = VDP.IO_MOUSEY;
	}
	d->mouse_present = mouse_present;
	d->mouse_held = mouse_held;
	d->pad_held = pad_held;
	d->mouse_dx = dbg_dx;
	d->mouse_dy = dbg_dy;
	dbg_dx = dbg_dy = 0;
}
#endif

// Block interrupts around a read-modify-write of the shared edge set. The
// sampler runs at 100Hz and would otherwise be free to fire between the read
// and the clear, dropping a press.
static inline uint32_t IrqBlock(void)
{
	uint32_t sr, masked;

	__asm__ __volatile__ ("stc sr,%0" : "=r" (sr));
	masked = sr | 0x000000F0;
	__asm__ __volatile__ ("ldc %0,sr" : : "r" (masked));

	return sr;
}

static inline void IrqRestore(uint32_t sr)
{
	__asm__ __volatile__ ("ldc %0,sr" : : "r" (sr));
}

uint16_t LP_PadHeld(void)
{
	return pad_held;
}

uint16_t LP_PadEdges(void)
{
	uint32_t sr = IrqBlock();
	uint16_t e  = pad_edges;

	pad_edges = 0;
	IrqRestore(sr);

	return e;
}

uint16_t LP_Pad2Held(void)
{
	return pad2_held;
}

uint16_t LP_Pad2Edges(void)
{
	uint32_t sr = IrqBlock();
	uint16_t e  = pad2_edges;

	pad2_edges = 0;
	IrqRestore(sr);

	return e;
}

int LP_Pad2Present(void)
{
	return pad2_present;
}

int LP_MousePresent(void)
{
	return mouse_present;
}

uint16_t LP_MouseHeld(void)
{
	return mouse_held;
}

// Consume the accumulated deltas and button press edges.
void LP_MouseTake(int32_t *dx, int32_t *dy, uint16_t *edges)
{
	uint32_t sr = IrqBlock();

	*dx = mouse_dx;
	*dy = mouse_dy;
	*edges = mouse_edges;
	mouse_dx = 0;
	mouse_dy = 0;
	mouse_edges = 0;
	IrqRestore(sr);
}
