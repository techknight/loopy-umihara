// Umihara Kawase for the Casio Loopy
// SPDX-License-Identifier: GPL-2.0-or-later
//
// Instruction semantics for the translated game code (tools/recomp65816.py),
// written against LOCAL copies of the processor registers. A chunk function
// loads the registers from `cpu` on entry and stores them back before it
// returns or calls something that uses `cpu` (the frame hook). Keeping them
// local lets the compiler hold them in machine registers and drop flag
// computations nothing reads; the semantics are those of snes/cpu.h, which
// the interpreter and the rest of the runtime use.

#ifndef UM_SNES_XLAT_H
#define UM_SNES_XLAT_H

#include "snes/cpu.h"
#include "snes/io.h"
#include "snes/run.h"

#define XL_LOAD()                                                             \
	uint16_t A = cpu.a, X = cpu.x, Y = cpu.y, S = cpu.s, D = cpu.d;       \
	uint8_t DB = cpu.db, PB = cpu.pb, N = cpu.n, V = cpu.v, Z = cpu.z,    \
	        C = cpu.c, M = cpu.m, XF = cpu.xf, DF = cpu.dflag, IF = cpu.i

#define XL_RELOAD()                                                           \
	(A = cpu.a, X = cpu.x, Y = cpu.y, S = cpu.s, D = cpu.d, DB = cpu.db,  \
	 PB = cpu.pb, N = cpu.n, V = cpu.v, Z = cpu.z, C = cpu.c, M = cpu.m,  \
	 XF = cpu.xf, DF = cpu.dflag, IF = cpu.i)

#define XL_SAVE()                                                             \
	(cpu.a = A, cpu.x = X, cpu.y = Y, cpu.s = S, cpu.d = D, cpu.db = DB,  \
	 cpu.pb = PB, cpu.n = N, cpu.v = V, cpu.z = Z, cpu.c = C, cpu.m = M,  \
	 cpu.xf = XF, cpu.dflag = DF, cpu.i = IF)

#define XL_GETP() ((uint8_t) ((N << 7) | (V << 6) | (M << 5) | (XF << 4) |    \
                              (DF << 3) | (IF << 2) | (Z << 1) | C))

// Native mode only (the emulation-mode instructions are the three at reset,
// which run through the same macros with cpu.e set; E forces 8-bit widths).
#define XL_SETP(p) do {                                                       \
	uint8_t xl_p = (uint8_t) (p);                                         \
	N = (xl_p >> 7) & 1; V = (xl_p >> 6) & 1; M = (xl_p >> 5) & 1;        \
	XF = (xl_p >> 4) & 1; DF = (xl_p >> 3) & 1; IF = (xl_p >> 2) & 1;     \
	Z = (xl_p >> 1) & 1; C = xl_p & 1;                                    \
	if (cpu.e) { M = 1; XF = 1; }                                         \
	if (XF) { X &= 0xFF; Y &= 0xFF; }                                     \
} while (0)

#define NZ8(v) (N = (uint8_t) (((v) >> 7) & 1), Z = (uint8_t) (((v) & 0xFF) == 0))
#define NZ16(v) (N = (uint8_t) (((v) >> 15) & 1), Z = (uint8_t) (((v) & 0xFFFF) == 0))

// Stack, bank 0.
#define PUSH8(val) do { um_wr8(S, (uint8_t) (val)); S = (uint16_t) (S - 1); } while (0)
#define PUSH16(val) do { uint16_t xl_w = (uint16_t) (val); PUSH8(xl_w >> 8); PUSH8(xl_w); } while (0)
#define PULL8() (S = (uint16_t) (S + 1), um_rd8(S))
// Uses the chunk's temporary xl_lo; S stays a plain local (no address taken).
#define PULL16() (S = (uint16_t) (S + 1), xl_lo = um_rd8(S),                  \
                  S = (uint16_t) (S + 1), (uint16_t) (xl_lo | (um_rd8(S) << 8)))

#define XL_ADC8(data) do {                                                    \
	int al = A & 0xFF, d8 = (int) ((data) & 0xFF), r;                     \
	if (!DF) {                                                            \
		r = al + d8 + C;                                              \
	} else {                                                              \
		r = (al & 0x0F) + (d8 & 0x0F) + C;                            \
		if (r > 0x09) r += 0x06;                                      \
		C = r > 0x0F;                                                 \
		r = (al & 0xF0) + (d8 & 0xF0) + (C << 4) + (r & 0x0F);        \
	}                                                                     \
	V = ((~(al ^ d8) & (al ^ r) & 0x80) != 0);                            \
	if (DF && r > 0x9F) r += 0x60;                                        \
	C = r > 0xFF;                                                         \
	NZ8(r);                                                               \
	A = (uint16_t) ((A & 0xFF00) | (r & 0xFF));                           \
} while (0)

#define XL_ADC16(data) do {                                                   \
	int aw = A, dw = (int) ((data) & 0xFFFF), r;                          \
	if (!DF) {                                                            \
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
	V = ((~(aw ^ dw) & (aw ^ r) & 0x8000) != 0);                          \
	if (DF && r > 0x9FFF) r += 0x6000;                                    \
	C = r > 0xFFFF;                                                       \
	NZ16(r);                                                              \
	A = (uint16_t) r;                                                     \
} while (0)

#define XL_SBC8(data) do {                                                    \
	int al = A & 0xFF, d8 = (int) (~(data) & 0xFF), r;                    \
	if (!DF) {                                                            \
		r = al + d8 + C;                                              \
	} else {                                                              \
		r = (al & 0x0F) + (d8 & 0x0F) + C;                            \
		if (r <= 0x0F) r -= 0x06;                                     \
		C = r > 0x0F;                                                 \
		r = (al & 0xF0) + (d8 & 0xF0) + (C << 4) + (r & 0x0F);        \
	}                                                                     \
	V = ((~(al ^ d8) & (al ^ r) & 0x80) != 0);                            \
	if (DF && r <= 0xFF) r -= 0x60;                                       \
	C = r > 0xFF;                                                         \
	NZ8(r);                                                               \
	A = (uint16_t) ((A & 0xFF00) | (r & 0xFF));                           \
} while (0)

#define XL_SBC16(data) do {                                                   \
	int aw = A, dw = (int) (~(data) & 0xFFFF), r;                         \
	if (!DF) {                                                            \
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
	V = ((~(aw ^ dw) & (aw ^ r) & 0x8000) != 0);                          \
	if (DF && r <= 0xFFFF) r -= 0x6000;                                   \
	C = r > 0xFFFF;                                                       \
	NZ16(r);                                                              \
	A = (uint16_t) r;                                                     \
} while (0)

#define XL_CMP8(reg, data) do { int r = (int) ((reg) & 0xFF) - (int) ((data) & 0xFF); C = r >= 0; NZ8(r); } while (0)
#define XL_CMP16(reg, data) do { int r = (int) ((reg) & 0xFFFF) - (int) ((data) & 0xFFFF); C = r >= 0; NZ16(r); } while (0)

// Shift/rotate/inc/dec/test-and-set on a value; each yields the new value.
#define XL_ASL8(v) (C = (uint8_t) (((v) >> 7) & 1), (v) = ((v) << 1) & 0xFF, NZ8(v), (v))
#define XL_ASL16(v) (C = (uint8_t) (((v) >> 15) & 1), (v) = ((v) << 1) & 0xFFFF, NZ16(v), (v))
#define XL_LSR8(v) (C = (uint8_t) ((v) & 1), (v) = ((v) & 0xFF) >> 1, NZ8(v), (v))
#define XL_LSR16(v) (C = (uint8_t) ((v) & 1), (v) = ((v) & 0xFFFF) >> 1, NZ16(v), (v))
#define XL_ROL8(v) (xl_c = C, C = (uint8_t) (((v) >> 7) & 1), (v) = (((v) << 1) | xl_c) & 0xFF, NZ8(v), (v))
#define XL_ROL16(v) (xl_c = C, C = (uint8_t) (((v) >> 15) & 1), (v) = (((v) << 1) | xl_c) & 0xFFFF, NZ16(v), (v))
#define XL_ROR8(v) (xl_c = C, C = (uint8_t) ((v) & 1), (v) = (((v) & 0xFF) >> 1) | ((uint32_t) xl_c << 7), NZ8(v), (v))
#define XL_ROR16(v) (xl_c = C, C = (uint8_t) ((v) & 1), (v) = (((v) & 0xFFFF) >> 1) | ((uint32_t) xl_c << 15), NZ16(v), (v))
#define XL_INC8(v) ((v) = ((v) + 1) & 0xFF, NZ8(v), (v))
#define XL_INC16(v) ((v) = ((v) + 1) & 0xFFFF, NZ16(v), (v))
#define XL_DEC8(v) ((v) = ((v) - 1) & 0xFF, NZ8(v), (v))
#define XL_DEC16(v) ((v) = ((v) - 1) & 0xFFFF, NZ16(v), (v))
#define XL_TSB8(v) (Z = (uint8_t) (((A & (v)) & 0xFF) == 0), (v) = ((v) | A) & 0xFF, (v))
#define XL_TSB16(v) (Z = (uint8_t) (((A & (v)) & 0xFFFF) == 0), (v) = ((v) | A) & 0xFFFF, (v))
#define XL_TRB8(v) (Z = (uint8_t) (((A & (v)) & 0xFF) == 0), (v) = (v) & ~(uint32_t) A & 0xFF, (v))
#define XL_TRB16(v) (Z = (uint8_t) (((A & (v)) & 0xFFFF) == 0), (v) = (v) & ~(uint32_t) A & 0xFFFF, (v))

#define XL_XCE() do {                                                         \
	uint8_t xl_t = C;                                                     \
	C = cpu.e;                                                            \
	cpu.e = xl_t;                                                         \
	if (cpu.e) { M = 1; XF = 1; X &= 0xFF; Y &= 0xFF;                     \
	             S = (uint16_t) (0x0100 | (S & 0xFF)); }                  \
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
