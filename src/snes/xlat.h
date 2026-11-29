// Umihara Kawase for the Casio Loopy
// Copyright (C) 2026 Derek Quenneville
// SPDX-License-Identifier: GPL-2.0-or-later
//
// Instruction semantics for the translated game code (tools/recomp65816.py),
// written against LOCAL copies of the processor registers. A chunk function
// loads the registers from `cpu` on entry and stores them back before it
// returns or calls something that uses `cpu` (the frame hook). The semantics
// are those of snes/cpu.h, which the interpreter and runtime use.
//
// N and Z are kept together in one signed 32-bit local, NZ: a result is
// stored sign-extended from its width, so N is `NZ < 0` and Z is "low 16
// bits of NZ are zero" for 8- and 16-bit results alike; BIT and PLP, which
// set N and Z independently, store `(N ? INT32_MIN : 0) | (Z ? 0 : 1)`.

#ifndef UM_SNES_XLAT_H
#define UM_SNES_XLAT_H

#include "snes/cpu.h"
#include "snes/io.h"
#include "snes/run.h"

// Runaway-loop guard: host builds stop the core when a chunk entry or a
// backward branch has run too often without a frame (a bug catcher for
// the translation); the cartridge build leaves it out.
#ifdef UM_HOST
#define UM_BUDGET(ret) do { if (--um_budget < 0) { XL_SAVE(); return (ret) | UM_EXIT_BUDGET; } } while (0)
#else
#define UM_BUDGET(ret) do { } while (0)
#endif

// Chunks of the hottest blocks (tools/recomp65816.py HOT_INSTS) run from
// RAM on the cartridge: the startup code copies .ramfunc there with .data.
#ifdef CASIO_LOOPY
#define UM_HOT __attribute__((section(".ramfunc")))
#else
#define UM_HOT
#endif

// Direct page check: the translation takes D as 0 outside 80:BD28-BD69
// (tools/recomp65816.py D_NONZERO). Host builds stop with a trap at the
// instruction after a TCD/PLD, or at a chunk entry, where D is not 0.
#ifdef UM_HOST
#define UM_DZERO(ret) do { if (D) { XL_SAVE(); return (ret) | UM_EXIT_TRAP; } } while (0)
#define UM_DZERO_ENTRY() do { if (D && ((pc & 0x7FFFFFu) - 0x00BD28u) > 0x41u) { XL_SAVE(); return pc | UM_EXIT_TRAP; } } while (0)
#else
#define UM_DZERO(ret) do { } while (0)
#define UM_DZERO_ENTRY() do { } while (0)
#endif

// Nested calls (tools/recomp65816.py call): a JSR or JSL into another
// chunk, or through a table, calls um_ncall (run.c), which runs the callee
// and, if it does not come straight back to the call's return address,
// dispatches as the run loop does until it does; then the caller reloads
// its registers and goes on there by goto.
//
// um_nest_stop is S just after the innermost pending nested call pushed its
// return address (0xFFFF with none). Its frame is live while S stays at or
// below it, and each level of C calls should be such a frame:
// - a chunk's return switch takes its local goto only for a return that
//   leaves S at or below um_nest_stop; one pulled from the innermost
//   pending call's frame or above goes up to that call (else the callee's
//   chunk would go on with the caller's code one C level deeper, and a
//   loop of such calls would nest without end);
// - a call nests only while S is below um_nest_stop (at or above it, the
//   innermost pending frame is gone and that level must see it first).
// The C stack bounds the nesting as well (run.c um_nest_room).
extern uint16_t um_nest_stop;

// Return switch check (tools/recomp65816.py return_switch): a chunk's RTS
// takes PB's bank, folded, as the chunk's own. Host builds stop with a
// trap if it is not.
#ifdef UM_HOST
#define UM_PBCHECK(bank, ret) do { if ((PB & 0x7Fu) != (bank)) { XL_SAVE(); return (ret) | UM_EXIT_TRAP; } } while (0)
#else
#define UM_PBCHECK(bank, ret) do { } while (0)
#endif

#define XL_NZ_FROM(n, z) ((int32_t) (((n) ? 0x80000000u : 0u) | ((z) ? 0u : 1u)))
#define XL_N() (NZ < 0)
#define XL_Z() ((uint16_t) NZ == 0)

// Only the registers most instructions use are chunk locals. The rest are
// used by few instructions (V: ADC/SBC/BIT/BVx; M, XF: REP/SEP/PHP/PLP and
// the run-time width tests; DF: ADC/SBC; IF: SEI/CLI; D: 80:BD28-BD69 and
// the checks; PB: returns and PHK) and stay in `cpu`: as locals they kept
// the SH compiler from giving A/X/Y/S real registers in large chunks.
#define V cpu.v
#define M cpu.m
#define XF cpu.xf
#define DF cpu.dflag
#define IF cpu.i
#define D cpu.d
#define PB cpu.pb

// UM_WIDTH_CHECK host builds (make -f Makefile.host XCFLAGS=-DUM_WIDTH_CHECK):
// before each instruction translated for one M (or X) width, report a run
// where the flag differs (src/snes/run.c um_width_trap, once per address).
// The translation's widths come from the static trace and the census
// (tools/um_widths.txt); content no census reached may run code with others.
#ifdef UM_WIDTH_CHECK
void um_width_trap(uint32_t pc, int want_m, int want_x);
#define UM_WCHECK_M(pc, m) do { if (M != (m)) um_width_trap((pc), (m), -1); } while (0)
#define UM_WCHECK_X(pc, x) do { if (XF != (x)) um_width_trap((pc), -1, (x)); } while (0)
#else
#define UM_WCHECK_M(pc, m) ((void) 0)
#define UM_WCHECK_X(pc, x) ((void) 0)
#endif

#define XL_LOAD()                                                             \
	uint16_t A = cpu.a, X = cpu.x, Y = cpu.y, S = cpu.s;                  \
	uint8_t DB = cpu.db, C = cpu.c;                                       \
	int32_t NZ = XL_NZ_FROM(cpu.n, cpu.z)

#define XL_RELOAD()                                                           \
	(A = cpu.a, X = cpu.x, Y = cpu.y, S = cpu.s, DB = cpu.db, C = cpu.c,  \
	 NZ = XL_NZ_FROM(cpu.n, cpu.z))

#define XL_SAVE()                                                             \
	(cpu.a = A, cpu.x = X, cpu.y = Y, cpu.s = S, cpu.db = DB,             \
	 cpu.n = (uint8_t) XL_N(), cpu.z = (uint8_t) XL_Z(), cpu.c = C)

#define XL_GETP() ((uint8_t) ((XL_N() << 7) | (V << 6) | (M << 5) | (XF << 4) | \
                              (DF << 3) | (IF << 2) | (XL_Z() << 1) | C))

#define XL_SETP(p) do {                                                       \
	uint8_t xl_p = (uint8_t) (p);                                         \
	NZ = XL_NZ_FROM(xl_p & 0x80, xl_p & 0x02);                            \
	V = (xl_p >> 6) & 1; M = (xl_p >> 5) & 1; XF = (xl_p >> 4) & 1;       \
	DF = (xl_p >> 3) & 1; IF = (xl_p >> 2) & 1; C = xl_p & 1;             \
	if (XF) { X &= 0xFF; Y &= 0xFF; }                                     \
} while (0)

#define NZ8(v) (NZ = (int32_t) (int8_t) (v))
#define NZ16(v) (NZ = (int32_t) (int16_t) (v))

// --- memory ------------------------------------------------------------------
//
// Bank-0 addresses (direct page, stack): one compare, then work RAM.
#define ZRD8(e) ((e) < 0x2000u ? um_wram[e] : um_rd8(e))
#define ZRD16(e) ((e) < 0x1FFFu ? (uint16_t) (um_wram[e] | (um_wram[(e) + 1] << 8)) : um_rd16z((uint16_t) (e)))
// A 16-bit value as one halfword store lays it out little-endian (the
// SNES's order) in um_wram: the SH-1 is big-endian, the host is not. The
// may_alias type lets such a store write into the byte array.
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
#define UM_LE16(v) ((uint16_t) ((((v) >> 8) & 0xFFu) | (((v) & 0xFFu) << 8)))
#else
#define UM_LE16(v) ((uint16_t) (v))
#endif
typedef uint16_t __attribute__((may_alias)) um_u16a;
#define ZWR8(e, val) do { uint8_t xl_b = (uint8_t) (val); if ((e) < 0x2000u) um_wram[e] = xl_b; else um_wr8(e, xl_b); } while (0)
#define ZWR16(e, val) do { uint16_t xl_w = (uint16_t) (val); \
	if ((e) < 0x1FFFu) { um_wram[e] = (uint8_t) xl_w; um_wram[(e) + 1] = (uint8_t) (xl_w >> 8); } \
	else um_wr16z((uint16_t) (e), xl_w); } while (0)

// Stack, bank 0.
#define PUSH8(val) do { ZWR8(S, val); S = (uint16_t) (S - 1); } while (0)
#define PUSH16(val) do { uint16_t xl_pw = (uint16_t) (val); PUSH8(xl_pw >> 8); PUSH8(xl_pw); } while (0)
#define PULL8() (S = (uint16_t) (S + 1), ZRD8(S))
// Uses the chunk's temporary xl_lo; S stays a plain local (no address taken).
#define PULL16() (S = (uint16_t) (S + 1), xl_lo = ZRD8(S),                     \
                  S = (uint16_t) (S + 1), (uint16_t) (xl_lo | (ZRD8(S) << 8)))

// --- arithmetic ------------------------------------------------------------------

// Flag groups an instruction's result is still needed for
// (tools/flow65816.py); the F macros leave the others out. A constant mask
// lets the compiler drop the unused code.
#define XLF_NZ 1
#define XLF_C 2
#define XLF_V 4
#define XLF_ALL 7

// ADC/SBC take the decimal flag as df: DF (tested at run time), or 0 in
// the binary-only forms (..FB) the translation uses wherever decimal mode
// cannot be set (tools/recomp65816.py decimal_window); host builds check
// that it is not (UM_DCHECK, run.c um_dflag_trap).
#ifdef UM_HOST
void um_dflag_trap(uint32_t pc);
#define UM_DCHECK(pc) do { if (DF) um_dflag_trap(pc); } while (0)
#else
#define UM_DCHECK(pc) do { } while (0)
#endif

// The data bank where the translation proved it (tools/recomp65816.py
// db_analysis), as its class: bank & $3F for a bank with bit 6 clear, $7E
// or $7F exactly. Host builds check the proof at every access built on it.
#define UM_DBCLASS(b) (!((b) & 0x40) ? ((b) & 0x3Fu) : (unsigned) (b))
#ifdef UM_HOST
void um_db_trap(uint32_t pc, unsigned want, unsigned db);
#define UM_DBCHECK(k, pc) do { if (UM_DBCLASS(DB) != (k)) um_db_trap(pc, k, DB); } while (0)
#else
#define UM_DBCHECK(k, pc) do { } while (0)
#endif

#define XL_ADC8FD(data, fl, df) do {                                          \
	int al = A & 0xFF, d8 = (int) ((data) & 0xFF), r;                     \
	if (!(df)) {                                                          \
		r = al + d8 + C;                                              \
	} else {                                                              \
		r = (al & 0x0F) + (d8 & 0x0F) + C;                            \
		if (r > 0x09) r += 0x06;                                      \
		C = r > 0x0F;                                                 \
		r = (al & 0xF0) + (d8 & 0xF0) + (C << 4) + (r & 0x0F);        \
	}                                                                     \
	if ((fl) & XLF_V) V = ((~(al ^ d8) & (al ^ r) & 0x80) != 0);          \
	if ((df) && r > 0x9F) r += 0x60;                                      \
	if ((fl) & XLF_C) C = r > 0xFF;                                       \
	if ((fl) & XLF_NZ) NZ8(r);                                            \
	A = (uint16_t) ((A & 0xFF00) | (r & 0xFF));                           \
} while (0)
#define XL_ADC8F(data, fl) XL_ADC8FD(data, fl, DF)
#define XL_ADC8FB(data, fl, pc) do { UM_DCHECK(pc); XL_ADC8FD(data, fl, 0); } while (0)
#define XL_ADC8(data) XL_ADC8F(data, XLF_ALL)

#define XL_ADC16FD(data, fl, df) do {                                         \
	int aw = A, dw = (int) ((data) & 0xFFFF), r;                          \
	if (!(df)) {                                                          \
		r = aw + dw + C;                                              \
	} else {                                                              \
		r = (aw & 0x000F) + (dw & 0x000F) + C;                        \
		if (r > 0x0009) r += 0x0006;                                  \
		C = r > 0x000F;                                               \
		r = (aw & 0x00F0) + (dw & 0x00F0) + (C << 4) + (r & 0x000F);  \
		if (r > 0x009F) r += 0x0060;                                  \
		C = r > 0x00FF;                                               \
		r = (aw & 0x0F00) + (dw & 0x0F00) + (C << 8) + (r & 0x00FF);  \
		if (r > 0x09FF) r += 0x0600;                                  \
		C = r > 0x0FFF;                                               \
		r = (aw & 0xF000) + (dw & 0xF000) + (C << 12) + (r & 0x0FFF); \
	}                                                                     \
	if ((fl) & XLF_V) V = ((~(aw ^ dw) & (aw ^ r) & 0x8000) != 0);        \
	if ((df) && r > 0x9FFF) r += 0x6000;                                  \
	if ((fl) & XLF_C) C = r > 0xFFFF;                                     \
	if ((fl) & XLF_NZ) NZ16(r);                                           \
	A = (uint16_t) r;                                                     \
} while (0)
#define XL_ADC16F(data, fl) XL_ADC16FD(data, fl, DF)
#define XL_ADC16FB(data, fl, pc) do { UM_DCHECK(pc); XL_ADC16FD(data, fl, 0); } while (0)
#define XL_ADC16(data) XL_ADC16F(data, XLF_ALL)

#define XL_SBC8FD(data, fl, df) do {                                          \
	int al = A & 0xFF, d8 = (int) (~(data) & 0xFF), r;                    \
	if (!(df)) {                                                          \
		r = al + d8 + C;                                              \
	} else {                                                              \
		r = (al & 0x0F) + (d8 & 0x0F) + C;                            \
		if (r <= 0x0F) r -= 0x06;                                     \
		C = r > 0x0F;                                                 \
		r = (al & 0xF0) + (d8 & 0xF0) + (C << 4) + (r & 0x0F);        \
	}                                                                     \
	if ((fl) & XLF_V) V = ((~(al ^ d8) & (al ^ r) & 0x80) != 0);          \
	if ((df) && r <= 0xFF) r -= 0x60;                                     \
	if ((fl) & XLF_C) C = r > 0xFF;                                       \
	if ((fl) & XLF_NZ) NZ8(r);                                            \
	A = (uint16_t) ((A & 0xFF00) | (r & 0xFF));                           \
} while (0)
#define XL_SBC8F(data, fl) XL_SBC8FD(data, fl, DF)
#define XL_SBC8FB(data, fl, pc) do { UM_DCHECK(pc); XL_SBC8FD(data, fl, 0); } while (0)
#define XL_SBC8(data) XL_SBC8F(data, XLF_ALL)

#define XL_SBC16FD(data, fl, df) do {                                         \
	int aw = A, dw = (int) (~(data) & 0xFFFF), r;                         \
	if (!(df)) {                                                          \
		r = aw + dw + C;                                              \
	} else {                                                              \
		r = (aw & 0x000F) + (dw & 0x000F) + C;                        \
		if (r <= 0x000F) r -= 0x0006;                                 \
		C = r > 0x000F;                                               \
		r = (aw & 0x00F0) + (dw & 0x00F0) + (C << 4) + (r & 0x000F);  \
		if (r <= 0x00FF) r -= 0x0060;                                 \
		C = r > 0x00FF;                                               \
		r = (aw & 0x0F00) + (dw & 0x0F00) + (C << 8) + (r & 0x00FF);  \
		if (r <= 0x0FFF) r -= 0x0600;                                 \
		C = r > 0x0FFF;                                               \
		r = (aw & 0xF000) + (dw & 0xF000) + (C << 12) + (r & 0x0FFF); \
	}                                                                     \
	if ((fl) & XLF_V) V = ((~(aw ^ dw) & (aw ^ r) & 0x8000) != 0);        \
	if ((df) && r <= 0xFFFF) r -= 0x6000;                                 \
	if ((fl) & XLF_C) C = r > 0xFFFF;                                     \
	if ((fl) & XLF_NZ) NZ16(r);                                           \
	A = (uint16_t) r;                                                     \
} while (0)
#define XL_SBC16F(data, fl) XL_SBC16FD(data, fl, DF)
#define XL_SBC16FB(data, fl, pc) do { UM_DCHECK(pc); XL_SBC16FD(data, fl, 0); } while (0)
#define XL_SBC16(data) XL_SBC16F(data, XLF_ALL)

#define XL_CMP8F(reg, data, fl) do {                                          \
	int r = (int) ((reg) & 0xFF) - (int) ((data) & 0xFF);                 \
	if ((fl) & XLF_C) C = r >= 0;                                         \
	if ((fl) & XLF_NZ) NZ8(r);                                            \
} while (0)
#define XL_CMP16F(reg, data, fl) do {                                         \
	int r = (int) ((reg) & 0xFFFF) - (int) ((data) & 0xFFFF);             \
	if ((fl) & XLF_C) C = r >= 0;                                         \
	if ((fl) & XLF_NZ) NZ16(r);                                           \
} while (0)
#define XL_CMP8(reg, data) XL_CMP8F(reg, data, XLF_ALL)
#define XL_CMP16(reg, data) XL_CMP16F(reg, data, XLF_ALL)

// BIT: N and V from the operand's top bits, Z from A AND operand.
#define XL_BIT8F(data, fl) ((void) ((fl) & XLF_NZ ? (NZ = XL_NZ_FROM(((data) >> 7) & 1, ((A & (data)) & 0xFF) == 0)) : 0), \
	(void) ((fl) & XLF_V ? (V = (uint8_t) (((data) >> 6) & 1)) : 0))
#define XL_BIT16F(data, fl) ((void) ((fl) & XLF_NZ ? (NZ = XL_NZ_FROM(((data) >> 15) & 1, ((A & (data)) & 0xFFFF) == 0)) : 0), \
	(void) ((fl) & XLF_V ? (V = (uint8_t) (((data) >> 14) & 1)) : 0))
#define XL_BIT8(data) XL_BIT8F(data, XLF_ALL)
#define XL_BIT16(data) XL_BIT16F(data, XLF_ALL)
// Z only (BIT #imm, TSB, TRB): N unchanged.
#define XL_SETZ(z) (NZ = XL_NZ_FROM(XL_N(), (z)))

// Shift/rotate/inc/dec/test-and-set on a value; each yields the new value.
#define XL_FC(fl, e) ((void) ((fl) & XLF_C ? (C = (uint8_t) (e)) : 0))
#define XL_FNZ8(fl, v) ((void) ((fl) & XLF_NZ ? NZ8(v) : 0))
#define XL_FNZ16(fl, v) ((void) ((fl) & XLF_NZ ? NZ16(v) : 0))
#define XL_ASL8F(v, fl) (XL_FC(fl, ((v) >> 7) & 1), (v) = ((v) << 1) & 0xFF, XL_FNZ8(fl, v), (v))
#define XL_ASL16F(v, fl) (XL_FC(fl, ((v) >> 15) & 1), (v) = ((v) << 1) & 0xFFFF, XL_FNZ16(fl, v), (v))
#define XL_LSR8F(v, fl) (XL_FC(fl, (v) & 1), (v) = ((v) & 0xFF) >> 1, XL_FNZ8(fl, v), (v))
#define XL_LSR16F(v, fl) (XL_FC(fl, (v) & 1), (v) = ((v) & 0xFFFF) >> 1, XL_FNZ16(fl, v), (v))
#define XL_ROL8F(v, fl) (xl_c = C, XL_FC(fl, ((v) >> 7) & 1), (v) = (((v) << 1) | xl_c) & 0xFF, XL_FNZ8(fl, v), (v))
#define XL_ROL16F(v, fl) (xl_c = C, XL_FC(fl, ((v) >> 15) & 1), (v) = (((v) << 1) | xl_c) & 0xFFFF, XL_FNZ16(fl, v), (v))
#define XL_ROR8F(v, fl) (xl_c = C, XL_FC(fl, (v) & 1), (v) = (((v) & 0xFF) >> 1) | ((uint32_t) xl_c << 7), XL_FNZ8(fl, v), (v))
#define XL_ROR16F(v, fl) (xl_c = C, XL_FC(fl, (v) & 1), (v) = (((v) & 0xFFFF) >> 1) | ((uint32_t) xl_c << 15), XL_FNZ16(fl, v), (v))
#define XL_INC8F(v, fl) ((v) = ((v) + 1) & 0xFF, XL_FNZ8(fl, v), (v))
#define XL_INC16F(v, fl) ((v) = ((v) + 1) & 0xFFFF, XL_FNZ16(fl, v), (v))
#define XL_DEC8F(v, fl) ((v) = ((v) - 1) & 0xFF, XL_FNZ8(fl, v), (v))
#define XL_DEC16F(v, fl) ((v) = ((v) - 1) & 0xFFFF, XL_FNZ16(fl, v), (v))
#define XL_TSB8F(v, fl) ((void) ((fl) & XLF_NZ ? XL_SETZ(((A & (v)) & 0xFF) == 0) : 0), (v) = ((v) | A) & 0xFF, (v))
#define XL_TSB16F(v, fl) ((void) ((fl) & XLF_NZ ? XL_SETZ(((A & (v)) & 0xFFFF) == 0) : 0), (v) = ((v) | A) & 0xFFFF, (v))
#define XL_TRB8F(v, fl) ((void) ((fl) & XLF_NZ ? XL_SETZ(((A & (v)) & 0xFF) == 0) : 0), (v) = (v) & ~(uint32_t) A & 0xFF, (v))
#define XL_TRB16F(v, fl) ((void) ((fl) & XLF_NZ ? XL_SETZ(((A & (v)) & 0xFFFF) == 0) : 0), (v) = (v) & ~(uint32_t) A & 0xFFFF, (v))
#define XL_ASL8(v) XL_ASL8F(v, XLF_ALL)
#define XL_ASL16(v) XL_ASL16F(v, XLF_ALL)
#define XL_LSR8(v) XL_LSR8F(v, XLF_ALL)
#define XL_LSR16(v) XL_LSR16F(v, XLF_ALL)
#define XL_ROL8(v) XL_ROL8F(v, XLF_ALL)
#define XL_ROL16(v) XL_ROL16F(v, XLF_ALL)
#define XL_ROR8(v) XL_ROR8F(v, XLF_ALL)
#define XL_ROR16(v) XL_ROR16F(v, XLF_ALL)
#define XL_INC8(v) XL_INC8F(v, XLF_ALL)
#define XL_INC16(v) XL_INC16F(v, XLF_ALL)
#define XL_DEC8(v) XL_DEC8F(v, XLF_ALL)
#define XL_DEC16(v) XL_DEC16F(v, XLF_ALL)
#define XL_TSB8(v) XL_TSB8F(v, XLF_ALL)
#define XL_TSB16(v) XL_TSB16F(v, XLF_ALL)
#define XL_TRB8(v) XL_TRB8F(v, XLF_ALL)
#define XL_TRB16(v) XL_TRB16F(v, XLF_ALL)

// E is 0 after reset's SEI/CLC/XCE, and the translated REP/PLP leave out
// emulation mode's forced M/X (see REP in tools/recomp65816.py); a host
// build traps if an XCE ever sets E.
#ifdef UM_HOST
#define XL_XCE_TRAP(ret) do { if (cpu.e) { XL_SAVE(); return (ret) | UM_EXIT_TRAP; } } while (0)
#else
#define XL_XCE_TRAP(ret) do { } while (0)
#endif
#define XL_XCE(ret) do {                                                      \
	uint8_t xl_t = C;                                                     \
	C = cpu.e;                                                            \
	cpu.e = xl_t;                                                         \
	if (cpu.e) { M = 1; XF = 1; X &= 0xFF; Y &= 0xFF;                     \
	             S = (uint16_t) (0x0100 | (S & 0xFF)); }                  \
	XL_XCE_TRAP(ret);                                                     \
} while (0)

#define XL_MVN(dst, src) do {                                                 \
	DB = (dst);                                                           \
	do {                                                                  \
		um_wr8(((uint32_t) (dst) << 16) | Y, um_rd8(((uint32_t) (src) << 16) | X)); \
		if (XF) { X = (uint16_t) ((X + 1) & 0xFF); Y = (uint16_t) ((Y + 1) & 0xFF); } \
		else { X = (uint16_t) (X + 1); Y = (uint16_t) (Y + 1); }      \
		A = (uint16_t) (A - 1);                                       \
	} while (A != 0xFFFF);                                                \
} while (0)

#define XL_MVP(dst, src) do {                                                 \
	DB = (dst);                                                           \
	do {                                                                  \
		um_wr8(((uint32_t) (dst) << 16) | Y, um_rd8(((uint32_t) (src) << 16) | X)); \
		if (XF) { X = (uint16_t) ((X - 1) & 0xFF); Y = (uint16_t) ((Y - 1) & 0xFF); } \
		else { X = (uint16_t) (X - 1); Y = (uint16_t) (Y - 1); }      \
		A = (uint16_t) (A - 1);                                       \
	} while (A != 0xFFFF);                                                \
} while (0)

#endif
