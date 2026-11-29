// Umihara Kawase for the Casio Loopy
// Copyright (C) 2026 Derek Quenneville
// SPDX-License-Identifier: GPL-2.0-or-later
//
// One-instruction 65816 interpreter (see interp.h).

#ifdef UM_HOST
#include <stdio.h>
#include <stdlib.h>
#endif

#include "snes/cpu.h"
#include "snes/interp.h"
#include "snes/run.h"

unsigned long um_interp_count;

static uint32_t ipc;

static uint8_t Fetch8(void)
{
	uint8_t v = um_rd8(ipc);

	ipc = (ipc & 0xFF0000) | ((ipc + 1) & 0xFFFF);
	return v;
}

static uint16_t Fetch16(void)
{
	uint16_t lo = Fetch8();

	return (uint16_t) (lo | (Fetch8() << 8));
}

static uint32_t Fetch24(void)
{
	uint32_t lo = Fetch16();

	return lo | ((uint32_t) Fetch8() << 16);
}

typedef struct {
	uint32_t ea;
	int zero;     // bank 0, 16-bit wrap for the second byte
	int imm;      // immediate: value in ea
} ea_t;

static uint32_t Rd(ea_t e, int w16)
{
	if (e.imm)
		return e.ea;
	if (!w16)
		return um_rd8(e.ea);
	return e.zero ? um_rd16z((uint16_t) e.ea) : um_rd16(e.ea);
}

static void Wr(ea_t e, int w16, uint32_t v)
{
	if (!w16) {
		um_wr8(e.ea, (uint8_t) v);
		return;
	}
	if (e.zero)
		um_wr16z((uint16_t) e.ea, (uint16_t) v);
	else
		um_wr16(e.ea, (uint16_t) v);
}

// Read-modify-write stores the high byte first.
static void WrRmw(ea_t e, int w16, uint32_t v)
{
	if (!w16) {
		um_wr8(e.ea, (uint8_t) v);
		return;
	}
	if (e.zero)
		um_wr8((uint16_t) (e.ea + 1), (uint8_t) (v >> 8));
	else
		um_wr8((e.ea + 1) & 0xFFFFFF, (uint8_t) (v >> 8));
	um_wr8(e.ea, (uint8_t) v);
}

static ea_t Z(uint32_t a) { ea_t e = { a & 0xFFFF, 1, 0 }; return e; }
static ea_t L(uint32_t a) { ea_t e = { a & 0xFFFFFF, 0, 0 }; return e; }
static ea_t Imm(uint32_t v) { ea_t e = { v, 0, 1 }; return e; }

enum { M_IDX, M_SR, M_DP, M_IDL, M_IMM_M, M_IMM_X, M_ABS, M_ABL, M_IDY, M_IDP,
       M_ISRY, M_DPX, M_DPY, M_IDLY, M_ABY, M_ABX, M_ABLX };

static ea_t Ea(int mode)
{
	uint32_t db = (uint32_t) cpu.db << 16;

	switch (mode) {
	case M_IDX: return L(db | um_rd16z((uint16_t) (cpu.d + Fetch8() + cpu.x)));
	case M_SR: return Z((uint32_t) cpu.s + Fetch8());
	case M_DP: return Z((uint32_t) cpu.d + Fetch8());
	case M_IDL: return L(um_rd24z((uint16_t) (cpu.d + Fetch8())));
	case M_IMM_M: return Imm(cpu.m ? Fetch8() : Fetch16());
	case M_IMM_X: return Imm(cpu.xf ? Fetch8() : Fetch16());
	case M_ABS: return L(db | Fetch16());
	case M_ABL: return L(Fetch24());
	case M_IDY: return L((db | um_rd16z((uint16_t) (cpu.d + Fetch8()))) + cpu.y);
	case M_IDP: return L(db | um_rd16z((uint16_t) (cpu.d + Fetch8())));
	case M_ISRY: return L((db | um_rd16z((uint16_t) (cpu.s + Fetch8()))) + cpu.y);
	case M_DPX: return Z((uint32_t) cpu.d + Fetch8() + cpu.x);
	case M_DPY: return Z((uint32_t) cpu.d + Fetch8() + cpu.y);
	case M_IDLY: return L(um_rd24z((uint16_t) (cpu.d + Fetch8())) + cpu.y);
	case M_ABY: return L((db | Fetch16()) + cpu.y);
	case M_ABX: return L((db | Fetch16()) + cpu.x);
	case M_ABLX: return L(Fetch24() + cpu.x);
	}
	return Imm(0);
}

// Modes of the regular ORA/AND/EOR/ADC/STA/LDA/CMP/SBC column by low 5 bits.
static int Group1Mode(uint8_t lo)
{
	switch (lo) {
	case 0x01: return M_IDX;
	case 0x03: return M_SR;
	case 0x05: return M_DP;
	case 0x07: return M_IDL;
	case 0x09: return M_IMM_M;
	case 0x0D: return M_ABS;
	case 0x0F: return M_ABL;
	case 0x11: return M_IDY;
	case 0x12: return M_IDP;
	case 0x13: return M_ISRY;
	case 0x15: return M_DPX;
	case 0x17: return M_IDLY;
	case 0x19: return M_ABY;
	case 0x1D: return M_ABX;
	case 0x1F: return M_ABLX;
	}
	return -1;
}

static void Load(uint16_t *reg, uint32_t v, int w16, int is_a)
{
	if (w16) {
		*reg = (uint16_t) v;
		um_nz16(v);
	} else {
		*reg = is_a ? (uint16_t) ((*reg & 0xFF00) | (v & 0xFF)) : (uint16_t) (v & 0xFF);
		um_nz8(v);
	}
}

static void Shift(int kind, ea_t *e, int acc)
{
	int w16 = !cpu.m;
	uint32_t v = acc ? cpu.a : Rd(*e, w16);
	uint32_t r = 0;

	switch (kind) {
	case 0: r = w16 ? um_asl16(v) : um_asl8(v & 0xFF); break;
	case 1: r = w16 ? um_rol16(v) : um_rol8(v & 0xFF); break;
	case 2: r = w16 ? um_lsr16(v) : um_lsr8(v & 0xFF); break;
	case 3: r = w16 ? um_ror16(v) : um_ror8(v & 0xFF); break;
	case 4: r = w16 ? um_inc16(v) : um_inc8(v & 0xFF); break;
	case 5: r = w16 ? um_dec16(v) : um_dec8(v & 0xFF); break;
	case 6: r = w16 ? um_tsb16(v) : um_tsb8(v & 0xFF); break;
	case 7: r = w16 ? um_trb16(v) : um_trb8(v & 0xFF); break;
	}
	if (acc)
		cpu.a = w16 ? (uint16_t) r : (uint16_t) ((cpu.a & 0xFF00) | r);
	else
		WrRmw(*e, w16, r);
}

static uint32_t Branch(int cond)
{
	int8_t rel = (int8_t) Fetch8();

	if (cond)
		ipc = (ipc & 0xFF0000) | ((ipc + rel) & 0xFFFF);
	return ipc;
}

uint32_t um_interp_step(uint32_t pc)
{
	uint8_t op;
	int mode;
	ea_t e;
	uint32_t v, t;
	uint16_t at = (uint16_t) pc;

	++um_interp_count;
#ifdef UM_HOST
	// UM_INTERP_PCS=1: each address the interpreter runs, the first time,
	// to stderr (coverage: code the translation lacks).
	{
		static int on = -1;
		static uint32_t logged[4096];
		static unsigned n_logged;
		uint32_t a = pc & 0x7FFFFF;
		unsigned i;

		if (on < 0)
			on = getenv("UM_INTERP_PCS") != 0;
		if (on) {
			for (i = 0; i < n_logged && logged[i] != a; ++i)
				;
			if (i == n_logged && n_logged < 4096) {
				logged[n_logged++] = a;
				// S and the bytes either side of it: a return that
				// brought the core here left its address just below S.
				fprintf(stderr, "interp %02X:%04X frame %lu mx=%d%d S=%04X [%02X %02X %02X | %02X %02X %02X]\n",
				        (unsigned) (a >> 16), (unsigned) (a & 0xFFFF), um_frame, cpu.m, cpu.xf, cpu.s,
				        um_wram[(uint16_t) (cpu.s - 2) & 0x1FFF], um_wram[(uint16_t) (cpu.s - 1) & 0x1FFF],
				        um_wram[cpu.s & 0x1FFF], um_wram[(uint16_t) (cpu.s + 1) & 0x1FFF],
				        um_wram[(uint16_t) (cpu.s + 2) & 0x1FFF], um_wram[(uint16_t) (cpu.s + 3) & 0x1FFF]);
			}
		}
	}
#endif
	cpu.pb = (uint8_t) (pc >> 16);
	ipc = pc;
	op = Fetch8();

	if (op != 0x89 && (mode = Group1Mode(op & 0x1F)) >= 0) {
		int grp = op >> 5;
		int w16 = !cpu.m;

		e = Ea(mode);
		if (grp == 4) {   // STA
			Wr(e, w16, cpu.a);
			return ipc;
		}
		v = Rd(e, w16);
		switch (grp) {
		case 0: v = (cpu.a | v) & (w16 ? 0xFFFF : 0xFF); Load(&cpu.a, v, w16, 1); break;
		case 1: v = (cpu.a & v) & (w16 ? 0xFFFF : 0xFF); Load(&cpu.a, v, w16, 1); break;
		case 2: v = (cpu.a ^ v) & (w16 ? 0xFFFF : 0xFF); Load(&cpu.a, v, w16, 1); break;
		case 3: if (w16) um_adc16((uint16_t) v); else um_adc8((uint16_t) v); break;
		case 5: Load(&cpu.a, v, w16, 1); break;
		case 6: if (w16) um_cmp16(cpu.a, v); else um_cmp8(cpu.a, v); break;
		case 7: if (w16) um_sbc16((uint16_t) v); else um_sbc8((uint16_t) v); break;
		}
		return ipc;
	}

	switch (op) {
	// shifts / inc / dec / tsb / trb on memory and A
	case 0x06: e = Ea(M_DP); Shift(0, &e, 0); break;
	case 0x0E: e = Ea(M_ABS); Shift(0, &e, 0); break;
	case 0x16: e = Ea(M_DPX); Shift(0, &e, 0); break;
	case 0x1E: e = Ea(M_ABX); Shift(0, &e, 0); break;
	case 0x0A: Shift(0, &e, 1); break;
	case 0x26: e = Ea(M_DP); Shift(1, &e, 0); break;
	case 0x2E: e = Ea(M_ABS); Shift(1, &e, 0); break;
	case 0x36: e = Ea(M_DPX); Shift(1, &e, 0); break;
	case 0x3E: e = Ea(M_ABX); Shift(1, &e, 0); break;
	case 0x2A: Shift(1, &e, 1); break;
	case 0x46: e = Ea(M_DP); Shift(2, &e, 0); break;
	case 0x4E: e = Ea(M_ABS); Shift(2, &e, 0); break;
	case 0x56: e = Ea(M_DPX); Shift(2, &e, 0); break;
	case 0x5E: e = Ea(M_ABX); Shift(2, &e, 0); break;
	case 0x4A: Shift(2, &e, 1); break;
	case 0x66: e = Ea(M_DP); Shift(3, &e, 0); break;
	case 0x6E: e = Ea(M_ABS); Shift(3, &e, 0); break;
	case 0x76: e = Ea(M_DPX); Shift(3, &e, 0); break;
	case 0x7E: e = Ea(M_ABX); Shift(3, &e, 0); break;
	case 0x6A: Shift(3, &e, 1); break;
	case 0xE6: e = Ea(M_DP); Shift(4, &e, 0); break;
	case 0xEE: e = Ea(M_ABS); Shift(4, &e, 0); break;
	case 0xF6: e = Ea(M_DPX); Shift(4, &e, 0); break;
	case 0xFE: e = Ea(M_ABX); Shift(4, &e, 0); break;
	case 0x1A: Shift(4, &e, 1); break;
	case 0xC6: e = Ea(M_DP); Shift(5, &e, 0); break;
	case 0xCE: e = Ea(M_ABS); Shift(5, &e, 0); break;
	case 0xD6: e = Ea(M_DPX); Shift(5, &e, 0); break;
	case 0xDE: e = Ea(M_ABX); Shift(5, &e, 0); break;
	case 0x3A: Shift(5, &e, 1); break;
	case 0x04: e = Ea(M_DP); Shift(6, &e, 0); break;
	case 0x0C: e = Ea(M_ABS); Shift(6, &e, 0); break;
	case 0x14: e = Ea(M_DP); Shift(7, &e, 0); break;
	case 0x1C: e = Ea(M_ABS); Shift(7, &e, 0); break;

	// BIT
	case 0x89:
		v = cpu.m ? Fetch8() : Fetch16();
		cpu.z = ((cpu.a & v) & (cpu.m ? 0xFF : 0xFFFF)) == 0;
		break;
	case 0x24: case 0x2C: case 0x34: case 0x3C: {
		int w16 = !cpu.m;

		e = Ea(op == 0x24 ? M_DP : op == 0x2C ? M_ABS : op == 0x34 ? M_DPX : M_ABX);
		v = Rd(e, w16);
		cpu.z = ((cpu.a & v) & (w16 ? 0xFFFF : 0xFF)) == 0;
		cpu.n = (v >> (w16 ? 15 : 7)) & 1;
		cpu.v = (v >> (w16 ? 14 : 6)) & 1;
		break;
	}

	// STX / STY / STZ
	case 0x86: Wr(Ea(M_DP), !cpu.xf, cpu.x); break;
	case 0x8E: Wr(Ea(M_ABS), !cpu.xf, cpu.x); break;
	case 0x96: Wr(Ea(M_DPY), !cpu.xf, cpu.x); break;
	case 0x84: Wr(Ea(M_DP), !cpu.xf, cpu.y); break;
	case 0x8C: Wr(Ea(M_ABS), !cpu.xf, cpu.y); break;
	case 0x94: Wr(Ea(M_DPX), !cpu.xf, cpu.y); break;
	case 0x64: Wr(Ea(M_DP), !cpu.m, 0); break;
	case 0x74: Wr(Ea(M_DPX), !cpu.m, 0); break;
	case 0x9C: Wr(Ea(M_ABS), !cpu.m, 0); break;
	case 0x9E: Wr(Ea(M_ABX), !cpu.m, 0); break;

	// LDX / LDY / CPX / CPY
	case 0xA2: Load(&cpu.x, Rd(Ea(M_IMM_X), !cpu.xf), !cpu.xf, 0); break;
	case 0xA6: Load(&cpu.x, Rd(Ea(M_DP), !cpu.xf), !cpu.xf, 0); break;
	case 0xAE: Load(&cpu.x, Rd(Ea(M_ABS), !cpu.xf), !cpu.xf, 0); break;
	case 0xB6: Load(&cpu.x, Rd(Ea(M_DPY), !cpu.xf), !cpu.xf, 0); break;
	case 0xBE: Load(&cpu.x, Rd(Ea(M_ABY), !cpu.xf), !cpu.xf, 0); break;
	case 0xA0: Load(&cpu.y, Rd(Ea(M_IMM_X), !cpu.xf), !cpu.xf, 0); break;
	case 0xA4: Load(&cpu.y, Rd(Ea(M_DP), !cpu.xf), !cpu.xf, 0); break;
	case 0xAC: Load(&cpu.y, Rd(Ea(M_ABS), !cpu.xf), !cpu.xf, 0); break;
	case 0xB4: Load(&cpu.y, Rd(Ea(M_DPX), !cpu.xf), !cpu.xf, 0); break;
	case 0xBC: Load(&cpu.y, Rd(Ea(M_ABX), !cpu.xf), !cpu.xf, 0); break;
	case 0xE0: case 0xE4: case 0xEC:
		v = Rd(Ea(op == 0xE0 ? M_IMM_X : op == 0xE4 ? M_DP : M_ABS), !cpu.xf);
		if (cpu.xf) um_cmp8(cpu.x, v); else um_cmp16(cpu.x, v);
		break;
	case 0xC0: case 0xC4: case 0xCC:
		v = Rd(Ea(op == 0xC0 ? M_IMM_X : op == 0xC4 ? M_DP : M_ABS), !cpu.xf);
		if (cpu.xf) um_cmp8(cpu.y, v); else um_cmp16(cpu.y, v);
		break;

	// index increments
	case 0xE8: cpu.x = (uint16_t) ((cpu.x + 1) & (cpu.xf ? 0xFF : 0xFFFF)); if (cpu.xf) um_nz8(cpu.x); else um_nz16(cpu.x); break;
	case 0xC8: cpu.y = (uint16_t) ((cpu.y + 1) & (cpu.xf ? 0xFF : 0xFFFF)); if (cpu.xf) um_nz8(cpu.y); else um_nz16(cpu.y); break;
	case 0xCA: cpu.x = (uint16_t) ((cpu.x - 1) & (cpu.xf ? 0xFF : 0xFFFF)); if (cpu.xf) um_nz8(cpu.x); else um_nz16(cpu.x); break;
	case 0x88: cpu.y = (uint16_t) ((cpu.y - 1) & (cpu.xf ? 0xFF : 0xFFFF)); if (cpu.xf) um_nz8(cpu.y); else um_nz16(cpu.y); break;

	// transfers
	case 0xAA: Load(&cpu.x, cpu.a, !cpu.xf, 0); break;
	case 0xA8: Load(&cpu.y, cpu.a, !cpu.xf, 0); break;
	case 0x8A: Load(&cpu.a, cpu.x, !cpu.m, 1); break;
	case 0x98: Load(&cpu.a, cpu.y, !cpu.m, 1); break;
	case 0x9B: Load(&cpu.y, cpu.x, !cpu.xf, 0); break;
	case 0xBB: Load(&cpu.x, cpu.y, !cpu.xf, 0); break;
	case 0xBA: Load(&cpu.x, cpu.s, !cpu.xf, 0); break;
	case 0x9A: cpu.s = cpu.x; break;
	case 0x1B: cpu.s = cpu.a; break;
	case 0x3B: cpu.a = cpu.s; um_nz16(cpu.a); break;
	case 0x5B: cpu.d = cpu.a; um_nz16(cpu.d); break;
	case 0x7B: cpu.a = cpu.d; um_nz16(cpu.a); break;
	case 0xEB: cpu.a = (uint16_t) ((cpu.a >> 8) | (cpu.a << 8)); um_nz8(cpu.a); break;

	// stack
	case 0x48: if (cpu.m) um_push8((uint8_t) cpu.a); else um_push16(cpu.a); break;
	case 0xDA: if (cpu.xf) um_push8((uint8_t) cpu.x); else um_push16(cpu.x); break;
	case 0x5A: if (cpu.xf) um_push8((uint8_t) cpu.y); else um_push16(cpu.y); break;
	case 0x68: if (cpu.m) { v = um_pull8(); cpu.a = (uint16_t) ((cpu.a & 0xFF00) | v); um_nz8(v); } else { cpu.a = um_pull16(); um_nz16(cpu.a); } break;
	case 0xFA: if (cpu.xf) { cpu.x = um_pull8(); um_nz8(cpu.x); } else { cpu.x = um_pull16(); um_nz16(cpu.x); } break;
	case 0x7A: if (cpu.xf) { cpu.y = um_pull8(); um_nz8(cpu.y); } else { cpu.y = um_pull16(); um_nz16(cpu.y); } break;
	case 0x08: um_push8(um_getp()); break;
	case 0x28: um_setp(um_pull8()); break;
	case 0x8B: um_push8(cpu.db); break;
	case 0xAB: cpu.db = um_pull8(); um_nz8(cpu.db); break;
	case 0x0B: um_push16(cpu.d); break;
	case 0x2B: cpu.d = um_pull16(); um_nz16(cpu.d); break;
	case 0x4B: um_push8(cpu.pb); break;
	case 0xF4: um_push16(Fetch16()); break;
	case 0xD4: um_push16(um_rd16z((uint16_t) (cpu.d + Fetch8()))); break;
	case 0x62: { int16_t rel = (int16_t) Fetch16(); um_push16((uint16_t) (ipc + rel)); break; }

	// flags
	case 0xC2: um_setp((uint8_t) (um_getp() & ~Fetch8())); break;
	case 0xE2: um_setp((uint8_t) (um_getp() | Fetch8())); break;
	case 0x18: cpu.c = 0; break;
	case 0x38: cpu.c = 1; break;
	case 0x58: cpu.i = 0; break;
	case 0x78: cpu.i = 1; break;
	case 0xD8: cpu.dflag = 0; break;
	case 0xF8: cpu.dflag = 1; break;
	case 0xB8: cpu.v = 0; break;
	case 0xFB: um_xce(); break;
	case 0xEA: break;
	case 0x42: Fetch8(); break;

	// block moves
	case 0x54: { uint8_t dst = Fetch8(), src = Fetch8(); um_mvn(dst, src); break; }
	case 0x44: { uint8_t dst = Fetch8(), src = Fetch8(); um_mvp(dst, src); break; }

	// branches and jumps
	case 0x10: return Branch(!cpu.n);
	case 0x30: return Branch(cpu.n);
	case 0x50: return Branch(!cpu.v);
	case 0x70: return Branch(cpu.v);
	case 0x90: return Branch(!cpu.c);
	case 0xB0: return Branch(cpu.c);
	case 0xD0: return Branch(!cpu.z);
	case 0xF0: return Branch(cpu.z);
	case 0x80: return Branch(1);
	case 0x82: { int16_t rel = (int16_t) Fetch16(); return (ipc & 0xFF0000) | ((ipc + rel) & 0xFFFF); }
	case 0x4C: return (pc & 0xFF0000) | Fetch16();
	case 0x5C: t = Fetch24(); cpu.pb = (uint8_t) (t >> 16); return t;
	case 0x6C: return (pc & 0xFF0000) | um_rd16z(Fetch16());
	case 0x7C: t = Fetch16(); return (pc & 0xFF0000) | um_rd16((pc & 0xFF0000) | (uint16_t) (t + cpu.x));
	case 0xDC: t = um_rd24z(Fetch16()); cpu.pb = (uint8_t) (t >> 16); return t;
	case 0x20: t = Fetch16(); um_push16((uint16_t) (at + 2)); return (pc & 0xFF0000) | t;
	case 0xFC: t = Fetch16(); um_push16((uint16_t) (at + 2)); return (pc & 0xFF0000) | um_rd16((pc & 0xFF0000) | (uint16_t) (t + cpu.x));
	case 0x22: t = Fetch24(); um_push8(cpu.pb); um_push16((uint16_t) (at + 3)); cpu.pb = (uint8_t) (t >> 16); return t;
	case 0x60: return (pc & 0xFF0000) | (uint16_t) (um_pull16() + 1);
	case 0x6B: v = um_pull16(); cpu.pb = um_pull8(); return ((uint32_t) cpu.pb << 16) | (uint16_t) (v + 1);
	case 0x40: um_setp(um_pull8()); v = um_pull16(); cpu.pb = um_pull8(); return ((uint32_t) cpu.pb << 16) | v;

	default:   // BRK, COP, STP, WAI
		return pc | UM_EXIT_TRAP;
	}
	return ipc;
}
