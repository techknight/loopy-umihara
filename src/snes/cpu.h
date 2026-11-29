// Umihara Kawase for the Casio Loopy
// Copyright (C) 2026 Derek Quenneville
// SPDX-License-Identifier: GPL-2.0-or-later
//
// 65816 processor state and instruction semantics for the translated game
// code (tools/recomp65816.py, docs/port-design.md). These are the chip's
// defined behaviours (decimal mode included), written to match what a
// cycle-accurate emulator does; nothing in here is game-specific.

#ifndef UM_SNES_CPU_H
#define UM_SNES_CPU_H

#include <stdint.h>

#include "snes/bus.h"

typedef struct {
	uint16_t a, x, y, s, d;
	uint8_t db, pb;
	uint8_t n, v, m, xf, dflag, i, z, c, e;
} um_cpu_t;

extern um_cpu_t cpu;

static inline uint8_t um_getp(void)
{
	return (uint8_t) ((cpu.n << 7) | (cpu.v << 6) | (cpu.m << 5) | (cpu.xf << 4) |
	                  (cpu.dflag << 3) | (cpu.i << 2) | (cpu.z << 1) | cpu.c);
}

static inline void um_setp(uint8_t p)
{
	cpu.n = (p >> 7) & 1;
	cpu.v = (p >> 6) & 1;
	cpu.m = (p >> 5) & 1;
	cpu.xf = (p >> 4) & 1;
	cpu.dflag = (p >> 3) & 1;
	cpu.i = (p >> 2) & 1;
	cpu.z = (p >> 1) & 1;
	cpu.c = p & 1;
	if (cpu.e) {
		cpu.m = cpu.xf = 1;
	}
	if (cpu.xf) {
		cpu.x &= 0xFF;
		cpu.y &= 0xFF;
	}
}

static inline void um_xce(void)
{
	uint8_t c = cpu.c;

	cpu.c = cpu.e;
	cpu.e = c;
	if (cpu.e) {
		cpu.m = cpu.xf = 1;
		cpu.x &= 0xFF;
		cpu.y &= 0xFF;
		cpu.s = (uint16_t) (0x0100 | (cpu.s & 0xFF));
	}
}

static inline void um_nz8(uint32_t v)
{
	cpu.n = (v >> 7) & 1;
	cpu.z = (v & 0xFF) == 0;
}

static inline void um_nz16(uint32_t v)
{
	cpu.n = (v >> 15) & 1;
	cpu.z = (v & 0xFFFF) == 0;
}

// Stack (bank 0, 16-bit S in native mode).
static inline void um_push8(uint8_t v)
{
	um_wr8(cpu.s, v);
	cpu.s = (uint16_t) (cpu.s - 1);
}

static inline void um_push16(uint16_t v)
{
	um_push8((uint8_t) (v >> 8));
	um_push8((uint8_t) v);
}

static inline uint8_t um_pull8(void)
{
	cpu.s = (uint16_t) (cpu.s + 1);
	return um_rd8(cpu.s);
}

static inline uint16_t um_pull16(void)
{
	uint16_t lo = um_pull8();

	return (uint16_t) (lo | (um_pull8() << 8));
}

// ADC/SBC, binary and decimal.
static inline void um_adc8(uint16_t data)
{
	int al = cpu.a & 0xFF, d8 = data & 0xFF, r;

	if (!cpu.dflag) {
		r = al + d8 + cpu.c;
	} else {
		r = (al & 0x0F) + (d8 & 0x0F) + cpu.c;
		if (r > 0x09) r += 0x06;
		cpu.c = r > 0x0F;
		r = (al & 0xF0) + (d8 & 0xF0) + (cpu.c << 4) + (r & 0x0F);
	}
	cpu.v = ((~(al ^ d8) & (al ^ r) & 0x80) != 0);
	if (cpu.dflag && r > 0x9F) r += 0x60;
	cpu.c = r > 0xFF;
	um_nz8((uint32_t) r);
	cpu.a = (uint16_t) ((cpu.a & 0xFF00) | (r & 0xFF));
}

static inline void um_adc16(uint16_t data)
{
	int aw = cpu.a, dw = data, r;

	if (!cpu.dflag) {
		r = aw + dw + cpu.c;
	} else {
		r = (aw & 0x000F) + (dw & 0x000F) + cpu.c;
		if (r > 0x0009) r += 0x0006;
		cpu.c = r > 0x000F;
		r = (aw & 0x00F0) + (dw & 0x00F0) + (cpu.c << 4) + (r & 0x000F);
		if (r > 0x009F) r += 0x0060;
		cpu.c = r > 0x00FF;
		r = (aw & 0x0F00) + (dw & 0x0F00) + (cpu.c << 8) + (r & 0x00FF);
		if (r > 0x09FF) r += 0x0600;
		cpu.c = r > 0x0FFF;
		r = (aw & 0xF000) + (dw & 0xF000) + (cpu.c << 12) + (r & 0x0FFF);
	}
	cpu.v = ((~(aw ^ dw) & (aw ^ r) & 0x8000) != 0);
	if (cpu.dflag && r > 0x9FFF) r += 0x6000;
	cpu.c = r > 0xFFFF;
	um_nz16((uint32_t) r);
	cpu.a = (uint16_t) r;
}

static inline void um_sbc8(uint16_t data)
{
	int al = cpu.a & 0xFF, d8 = (~data) & 0xFF, r;

	if (!cpu.dflag) {
		r = al + d8 + cpu.c;
	} else {
		r = (al & 0x0F) + (d8 & 0x0F) + cpu.c;
		if (r <= 0x0F) r -= 0x06;
		cpu.c = r > 0x0F;
		r = (al & 0xF0) + (d8 & 0xF0) + (cpu.c << 4) + (r & 0x0F);
	}
	cpu.v = ((~(al ^ d8) & (al ^ r) & 0x80) != 0);
	if (cpu.dflag && r <= 0xFF) r -= 0x60;
	cpu.c = r > 0xFF;
	um_nz8((uint32_t) r);
	cpu.a = (uint16_t) ((cpu.a & 0xFF00) | (r & 0xFF));
}

static inline void um_sbc16(uint16_t data)
{
	int aw = cpu.a, dw = (~data) & 0xFFFF, r;

	if (!cpu.dflag) {
		r = aw + dw + cpu.c;
	} else {
		r = (aw & 0x000F) + (dw & 0x000F) + cpu.c;
		if (r <= 0x000F) r -= 0x0006;
		cpu.c = r > 0x000F;
		r = (aw & 0x00F0) + (dw & 0x00F0) + (cpu.c << 4) + (r & 0x000F);
		if (r <= 0x00FF) r -= 0x0060;
		cpu.c = r > 0x00FF;
		r = (aw & 0x0F00) + (dw & 0x0F00) + (cpu.c << 8) + (r & 0x00FF);
		if (r <= 0x0FFF) r -= 0x0600;
		cpu.c = r > 0x0FFF;
		r = (aw & 0xF000) + (dw & 0xF000) + (cpu.c << 12) + (r & 0x0FFF);
	}
	cpu.v = ((~(aw ^ dw) & (aw ^ r) & 0x8000) != 0);
	if (cpu.dflag && r <= 0xFFFF) r -= 0x6000;
	cpu.c = r > 0xFFFF;
	um_nz16((uint32_t) r);
	cpu.a = (uint16_t) r;
}

static inline void um_cmp8(uint32_t reg, uint32_t data)
{
	int r = (int) (reg & 0xFF) - (int) (data & 0xFF);

	cpu.c = r >= 0;
	um_nz8((uint32_t) r);
}

static inline void um_cmp16(uint32_t reg, uint32_t data)
{
	int r = (int) (reg & 0xFFFF) - (int) (data & 0xFFFF);

	cpu.c = r >= 0;
	um_nz16((uint32_t) r);
}

// Shifts, increments, TSB/TRB on a value; *_acc forms update A's width.
static inline uint32_t um_asl8(uint32_t v) { cpu.c = (v >> 7) & 1; v = (v << 1) & 0xFF; um_nz8(v); return v; }
static inline uint32_t um_asl16(uint32_t v) { cpu.c = (v >> 15) & 1; v = (v << 1) & 0xFFFF; um_nz16(v); return v; }
static inline uint32_t um_lsr8(uint32_t v) { cpu.c = v & 1; v = (v & 0xFF) >> 1; um_nz8(v); return v; }
static inline uint32_t um_lsr16(uint32_t v) { cpu.c = v & 1; v = (v & 0xFFFF) >> 1; um_nz16(v); return v; }
static inline uint32_t um_rol8(uint32_t v) { uint32_t c = cpu.c; cpu.c = (v >> 7) & 1; v = ((v << 1) | c) & 0xFF; um_nz8(v); return v; }
static inline uint32_t um_rol16(uint32_t v) { uint32_t c = cpu.c; cpu.c = (v >> 15) & 1; v = ((v << 1) | c) & 0xFFFF; um_nz16(v); return v; }
static inline uint32_t um_ror8(uint32_t v) { uint32_t c = cpu.c; cpu.c = v & 1; v = ((v & 0xFF) >> 1) | (c << 7); um_nz8(v); return v; }
static inline uint32_t um_ror16(uint32_t v) { uint32_t c = cpu.c; cpu.c = v & 1; v = ((v & 0xFFFF) >> 1) | (c << 15); um_nz16(v); return v; }
static inline uint32_t um_inc8(uint32_t v) { v = (v + 1) & 0xFF; um_nz8(v); return v; }
static inline uint32_t um_inc16(uint32_t v) { v = (v + 1) & 0xFFFF; um_nz16(v); return v; }
static inline uint32_t um_dec8(uint32_t v) { v = (v - 1) & 0xFF; um_nz8(v); return v; }
static inline uint32_t um_dec16(uint32_t v) { v = (v - 1) & 0xFFFF; um_nz16(v); return v; }
static inline uint32_t um_tsb8(uint32_t v) { cpu.z = ((cpu.a & v) & 0xFF) == 0; return (v | cpu.a) & 0xFF; }
static inline uint32_t um_tsb16(uint32_t v) { cpu.z = ((cpu.a & v) & 0xFFFF) == 0; return (v | cpu.a) & 0xFFFF; }
static inline uint32_t um_trb8(uint32_t v) { cpu.z = ((cpu.a & v) & 0xFF) == 0; return v & ~(uint32_t) cpu.a & 0xFF; }
static inline uint32_t um_trb16(uint32_t v) { cpu.z = ((cpu.a & v) & 0xFFFF) == 0; return v & ~(uint32_t) cpu.a & 0xFFFF; }

#define UM_ACC8(op) static inline uint16_t um_##op##8_acc(uint16_t a) { return (uint16_t) ((a & 0xFF00) | um_##op##8(a & 0xFF)); }
#define UM_ACC16(op) static inline uint16_t um_##op##16_acc(uint16_t a) { return (uint16_t) um_##op##16(a); }
UM_ACC8(asl) UM_ACC8(lsr) UM_ACC8(rol) UM_ACC8(ror) UM_ACC8(inc) UM_ACC8(dec)
UM_ACC16(asl) UM_ACC16(lsr) UM_ACC16(rol) UM_ACC16(ror) UM_ACC16(inc) UM_ACC16(dec)

// Block moves: the instruction repeats until A wraps to $FFFF; done here in
// one go. DB ends as the destination bank.
static inline void um_mvn(uint8_t dst, uint8_t src)
{
	cpu.db = dst;
	do {
		um_wr8(((uint32_t) dst << 16) | cpu.y, um_rd8(((uint32_t) src << 16) | cpu.x));
		if (cpu.xf) {
			cpu.x = (uint16_t) ((cpu.x + 1) & 0xFF);
			cpu.y = (uint16_t) ((cpu.y + 1) & 0xFF);
		} else {
			cpu.x = (uint16_t) (cpu.x + 1);
			cpu.y = (uint16_t) (cpu.y + 1);
		}
		cpu.a = (uint16_t) (cpu.a - 1);
	} while (cpu.a != 0xFFFF);
}

static inline void um_mvp(uint8_t dst, uint8_t src)
{
	cpu.db = dst;
	do {
		um_wr8(((uint32_t) dst << 16) | cpu.y, um_rd8(((uint32_t) src << 16) | cpu.x));
		if (cpu.xf) {
			cpu.x = (uint16_t) ((cpu.x - 1) & 0xFF);
			cpu.y = (uint16_t) ((cpu.y - 1) & 0xFF);
		} else {
			cpu.x = (uint16_t) (cpu.x - 1);
			cpu.y = (uint16_t) (cpu.y - 1);
		}
		cpu.a = (uint16_t) (cpu.a - 1);
	} while (cpu.a != 0xFFFF);
}

#endif
