// Umihara Kawase for the Casio Loopy
// Copyright (C) 2026 Derek Quenneville
// SPDX-License-Identifier: GPL-2.0-or-later
//
// Hand-written C for the costliest 65816 routines (snes/hand.h). The
// translated code calls one at the routine's entry; it does what the
// routine's instructions do to the registers, the flags and memory, and
// returns the PC the routine leaves to, which the dispatch loops take as
// they take any chunk's. It returns 0, and the translated code runs the
// routine, when the processor is in a state the routine was not written
// for (8-bit registers at entry, decimal or emulation mode, a direct page
// other than 0): the routine is then still exact, only not fast.
//
// Host builds check every call when UM_HAND_CHECK is set: the interpreter
// (snes/interp.c) runs the routine from the same state, and the registers,
// flags, PC and all of work RAM must come out the same.

#include <string.h>

#include "snes/bus.h"
#include "snes/cpu.h"
#include "snes/hand.h"
#include "snes/interp.h"
#include "snes/run.h"

// Work RAM by address (low RAM, or $7E:xxxx as the index).
#define R8(i) um_wram[(i)]
#define R16(i) ((uint16_t) (um_wram[(i)] | (um_wram[(i) + 1] << 8)))
#define W16(i, val) do { uint16_t w16_ = (uint16_t) (val); \
	um_wram[(i)] = (uint8_t) w16_; um_wram[(i) + 1] = (uint8_t) (w16_ >> 8); } while (0)

// Bank-0 bytes (the stack), as the translation's ZRD8/ZWR8.
static inline uint8_t Z8(uint16_t a)
{
	return a < 0x2000u ? um_wram[a] : um_rd8(a);
}

static inline void ZW8(uint16_t a, uint8_t v)
{
	if (a < 0x2000u)
		um_wram[a] = v;
	else
		um_wr8(a, v);
}

// The routines run from RAM on the cartridge, as the hottest translated
// chunks do (the startup code copies .ramfunc there).
#ifdef CASIO_LOOPY
#define HAND_RAM __attribute__((section(".ramhand")))   // tools/loopy.ld: placed by row
#else
#define HAND_RAM
#endif

// ADC/SBC in binary mode (decimal mode is refused at entry), 16-bit.
#define ADC16(m) do { uint32_t m_ = (uint16_t) (m), r_ = (uint32_t) a + m_ + c; \
	v = (uint8_t) ((~(a ^ m_) & (a ^ r_) & 0x8000u) != 0); c = (uint8_t) (r_ > 0xFFFFu); \
	a = (uint16_t) r_; } while (0)
#define SBC16(m) ADC16(~(uint32_t) (m) & 0xFFFFu)

// 81:E811-E9F6, the sprite builder (docs/physics.md: an actor's pieces,
// 6-byte records from $7E:8000,X, $8C of them, $80/$82 the screen origin).
// Each piece on screen becomes an OAM entry in the buffer at $1BE0: from
// $027C upwards when $8C is positive, from $027E downwards when its top
// bit is set; four entries' size and X-high bits go into a byte of $1DE0.
// Entered by JSL with 16-bit A and index registers. The exits keep the
// original's: PLB; RTL normally, PLB; RTS (81:E80F, E903) when the buffer
// is full, which leaves the JSL's bank byte on the stack.
//
// The direct-page and absolute words it works on ($80-$8F, $027C, $027E)
// are kept in locals and written back at the exit: nothing else runs in
// between, so memory ends the same, and the console charges every work
// RAM access by its row (half the routine's cost went on them). k86 is
// $86 in its low byte and $87 in its high one, and so on. Writes that
// leave low RAM go through the bus, and could come back to those words
// through a bank's mirror: the words are written back before and read
// again after (FLUSH/RELOAD), which no run of the game has needed.
HAND_RAM uint32_t um_hand_01E811(void)
{
	uint16_t a, x, y, s;
	uint16_t k80, k82, k86, k88, k8c, k8e, k27c, k27e;
	uint8_t c, v, db, al, t;
	uint32_t pc;
	int rtl;

	if (cpu.m || cpu.xf || cpu.e || cpu.dflag || cpu.d)
		return 0;
	// The stack bytes it touches (S-1 .. S+3) must not be those words
	// ($80-$8F, $027C-$027F): S-1 outside $7C-$8F and $0278-$027F.
	s = cpu.s;
	if ((uint16_t) (s - 1 - 0x7C) < 0x14 || (uint16_t) (s - 1 - 0x0278) < 0x08)
		return 0;
	a = cpu.a;
	x = cpu.x;
	y = cpu.y;
	c = cpu.c;
	v = cpu.v;
#define RELOAD() (k80 = R16(0x80), k82 = R16(0x82), k86 = R16(0x86), k88 = R16(0x88), \
	k8c = R16(0x8C), k8e = R16(0x8E), k27c = R16(0x027C), k27e = R16(0x027E))
#define FLUSH() do { W16(0x86, k86); W16(0x88, k88); W16(0x8C, k8c); W16(0x8E, k8e); \
	W16(0x027C, k27c); W16(0x027E, k27e); } while (0)
	RELOAD();
	// PHB; PHK; PLB
	ZW8(s, cpu.db);
	s = (uint16_t) (s - 1);
	ZW8(s, cpu.pb);
	db = cpu.pb;
	// E814 LDA $8C; BNE; BPL
	a = k8c;
	if (a == 0)
		goto exit_e9f3;
	if (a & 0x8000u)
		goto neg;

	// --- $8C positive: entries from $027C upwards -------------------------
	// E820 LDA $027C; AND #$000C; LSR; LSR; TAY; LDA $E9EF,Y; STA $86
	a = k27c & 0x000Cu;
	c = (uint8_t) (a & 1);
	a >>= 1;
	c = (uint8_t) (a & 1);
	a >>= 1;
	y = a;
	a = um_rd16((((uint32_t) db << 16) | 0xE9EFu) + y);
	k86 = a;
	// SEP #$20; LDA #$FF; STA $87; STZ $88
	a = (uint16_t) ((a & 0xFF00u) | 0xFFu);
	k86 = (uint16_t) ((k86 & 0x00FFu) | 0xFF00u);
	k88 &= 0xFF00u;
pos_loop:
	// E836 REP #$20; LDA $027C; CMP $027E; BCS E80F
	a = k27c;
	c = (uint8_t) (a >= k27e);
	if (c)
		goto exit_rts;
	// E840 LDA $82; CLC; ADC $7E8002,X; CMP #$00E0; BCC; CMP #$FFE0; BCC
	a = k82;
	c = 0;
	ADC16(R16(0x8002u + x));
	c = (uint8_t) (a >= 0x00E0u);
	if (c) {
		c = (uint8_t) (a >= 0xFFE0u);
		if (!c)
			goto pos_skip;
	}
	// E851 XBA; AND #$FF00; STA $8E
	a = (uint16_t) ((a >> 8) | (a << 8));
	a &= 0xFF00u;
	k8e = a;
	// E857 LDA $80; CLC; ADC $7E8000,X; CMP #$0100; BCC; CMP #$FFE0; BCS
	a = k80;
	c = 0;
	ADC16(R16(0x8000u + x));
	c = (uint8_t) (a >= 0x0100u);
	if (!c)
		goto pos_e87f;
	c = (uint8_t) (a >= 0xFFE0u);
	if (c)
		goto pos_e876;
pos_skip:
	// E868 TXA; CLC; ADC #6; TAX; SEP #$20; DEC $8C; BEQ E8CD; BRA E836
	a = x;
	c = 0;
	ADC16(6);
	x = a;
	t = (uint8_t) (k8c - 1);
	k8c = (uint16_t) ((k8c & 0xFF00u) | t);
	if (t == 0)
		goto pos_e8cd;
	goto pos_loop;
pos_e876:
	// TAY; LDA $86; AND #$0055; TSB $88 (16-bit); TYA
	y = a;
	a = k86 & 0x0055u;
	k88 |= a;
	a = y;
pos_e87f:
	// AND #$00FF; ORA $8E; STA $8E
	a &= 0x00FFu;
	a |= k8e;
	k8e = a;
	// SEP #$20; LDA $86; TRB $87; LDA $7E8005,X; AND #$20; BEQ;
	// LDA $86; AND #$AA; TSB $88
	al = (uint8_t) k86;
	k86 &= (uint16_t) ~(al << 8);
	al = (uint8_t) (R8(0x8005u + x) & 0x20);
	if (al) {
		al = (uint8_t) (k86 & 0xAA);
		k88 |= al;
	}
	a = (uint16_t) ((a & 0xFF00u) | al);
	// E89A REP #$20; LDY $027C; LDA $8E; STA $1BE0,Y;
	// LDA $7E8004,X; ORA #$2000; STA $1BE2,Y
	y = k27c;
	a = k8e;
	if ((uint32_t) 0x1BE0u + y < 0x1FFFu) {
		W16(0x1BE0u + y, a);
	} else {
		FLUSH();
		um_wr16(((((uint32_t) db << 16) | 0x1BE0u) + y) & 0xFFFFFFu, a);
		RELOAD();
	}
	a = (uint16_t) (R16(0x8004u + x) | 0x2000u);
	if ((uint32_t) 0x1BE2u + y < 0x1FFFu) {
		W16(0x1BE2u + y, a);
	} else {
		FLUSH();
		um_wr16(((((uint32_t) db << 16) | 0x1BE2u) + y) & 0xFFFFFFu, a);
		RELOAD();
	}
	// TYA; CLC; ADC #4; STA $027C; TXA; CLC; ADC #6; TAX
	a = y;
	c = 0;
	ADC16(4);
	k27c = a;
	a = x;
	c = 0;
	ADC16(6);
	x = a;
	// SEP #$20; DEC $8C; BEQ E8DA; LDA $86; ASL; ASL; STA $86; BCS E8DA
	t = (uint8_t) (k8c - 1);
	k8c = (uint16_t) ((k8c & 0xFF00u) | t);
	if (t == 0)
		goto pos_e8da;
	al = (uint8_t) k86;
	c = (uint8_t) (al >> 7);
	al = (uint8_t) (al << 1);
	c = (uint8_t) (al >> 7);
	al = (uint8_t) (al << 1);
	k86 = (uint16_t) ((k86 & 0xFF00u) | al);
	a = (uint16_t) ((a & 0xFF00u) | al);
	if (c)
		goto pos_e8da;
	goto pos_loop;
pos_e8cd:
	// SEP #$20; LDA $86; AND #$03; CMP #$03; BNE E8DA; JMP E9F3
	al = (uint8_t) (k86 & 0x03);
	a = (uint16_t) ((a & 0xFF00u) | al);
	c = (uint8_t) (al >= 0x03);
	if (al == 0x03)
		goto exit_e9f3;
pos_e8da:
	// REP #$20; LDA $027C; DEC; LSR x4; TAY
	a = (uint16_t) (k27c - 1);
	c = (uint8_t) (a & 1);
	a >>= 1;
	c = (uint8_t) (a & 1);
	a >>= 1;
	c = (uint8_t) (a & 1);
	a >>= 1;
	c = (uint8_t) (a & 1);
	a >>= 1;
	y = a;
	// SEP #$20; LDA $1DE0,Y; AND $87; ORA $88; STA $1DE0,Y
	if ((uint32_t) 0x1DE0u + y < 0x1FFFu) {
		al = (uint8_t) ((R8(0x1DE0u + y) & (k86 >> 8)) | (uint8_t) k88);
		R8(0x1DE0u + y) = al;
	} else {
		uint32_t ea = ((((uint32_t) db << 16) | 0x1DE0u) + y) & 0xFFFFFFu;

		FLUSH();
		al = (uint8_t) ((um_rd8(ea) & (k86 >> 8)) | (uint8_t) k88);
		um_wr8(ea, al);
		RELOAD();
	}
	// LDY #$FF03; STY $86; STZ $88; LDA $8C; BEQ E8FF; JMP E836
	y = 0xFF03u;
	k86 = y;
	k88 &= 0xFF00u;
	al = (uint8_t) k8c;
	a = (uint16_t) ((a & 0xFF00u) | al);
	if (al == 0)
		goto exit_rtl;
	goto pos_loop;

	// --- $8C's top bit set: entries from $027E downwards ------------------
neg:
	// E905 AND #$7FFF; BNE; JMP E9F3
	a &= 0x7FFFu;
	if (a == 0)
		goto exit_e9f3;
	// E90D STA $8C; LDA $027E; DEC; AND #$000C; LSR; LSR; TAY;
	// LDA $E9EF,Y; STA $86
	k8c = a;
	a = (uint16_t) ((k27e - 1) & 0x000Cu);
	c = (uint8_t) (a & 1);
	a >>= 1;
	c = (uint8_t) (a & 1);
	a >>= 1;
	y = a;
	a = um_rd16((((uint32_t) db << 16) | 0xE9EFu) + y);
	k86 = a;
	// SEP #$20; LDA #$FF; STA $87; STZ $88
	a = (uint16_t) ((a & 0xFF00u) | 0xFFu);
	k86 = (uint16_t) ((k86 & 0x00FFu) | 0xFF00u);
	k88 &= 0xFF00u;
neg_loop:
	// E926 REP #$20; LDA $027C; CMP $027E; BCS E903
	a = k27c;
	c = (uint8_t) (a >= k27e);
	if (c)
		goto exit_rts;
	// E930 LDA $82; CLC; ADC $7E8002,X; CMP #$00E0; BCC; CMP #$FFE0; BCC
	a = k82;
	c = 0;
	ADC16(R16(0x8002u + x));
	c = (uint8_t) (a >= 0x00E0u);
	if (c) {
		c = (uint8_t) (a >= 0xFFE0u);
		if (!c)
			goto neg_skip;
	}
	// E941 XBA; AND #$FF00; STA $8E
	a = (uint16_t) ((a >> 8) | (a << 8));
	a &= 0xFF00u;
	k8e = a;
	// E947 LDA $80; CLC; ADC $7E8000,X; CMP #$0100; BCC; CMP #$FFE0; BCS
	a = k80;
	c = 0;
	ADC16(R16(0x8000u + x));
	c = (uint8_t) (a >= 0x0100u);
	if (!c)
		goto neg_e96f;
	c = (uint8_t) (a >= 0xFFE0u);
	if (c)
		goto neg_e966;
neg_skip:
	// E958 TXA; CLC; ADC #6; TAX; SEP #$20; DEC $8C; BEQ E9BD; BRA E926
	a = x;
	c = 0;
	ADC16(6);
	x = a;
	t = (uint8_t) (k8c - 1);
	k8c = (uint16_t) ((k8c & 0xFF00u) | t);
	if (t == 0)
		goto neg_e9bd;
	goto neg_loop;
neg_e966:
	// TAY; LDA $86; AND #$0055; TSB $88 (16-bit); TYA
	y = a;
	a = k86 & 0x0055u;
	k88 |= a;
	a = y;
neg_e96f:
	// AND #$00FF; ORA $8E; STA $8E
	a &= 0x00FFu;
	a |= k8e;
	k8e = a;
	// SEP #$20; LDA $86; TRB $87; LDA $7E8005,X; AND #$20; BEQ;
	// LDA $86; AND #$AA; TSB $88
	al = (uint8_t) k86;
	k86 &= (uint16_t) ~(al << 8);
	al = (uint8_t) (R8(0x8005u + x) & 0x20);
	if (al) {
		al = (uint8_t) (k86 & 0xAA);
		k88 |= al;
	}
	a = (uint16_t) ((a & 0xFF00u) | al);
	// E98A REP #$20; LDA $027E; SEC; SBC #4; TAY; LDA $8E; STA $1BE0,Y;
	// LDA $7E8004,X; ORA #$2000; STA $1BE2,Y; STY $027E
	a = k27e;
	c = 1;
	SBC16(4);
	y = a;
	a = k8e;
	if ((uint32_t) 0x1BE0u + y < 0x1FFFu) {
		W16(0x1BE0u + y, a);
	} else {
		FLUSH();
		um_wr16(((((uint32_t) db << 16) | 0x1BE0u) + y) & 0xFFFFFFu, a);
		RELOAD();
	}
	a = (uint16_t) (R16(0x8004u + x) | 0x2000u);
	if ((uint32_t) 0x1BE2u + y < 0x1FFFu) {
		W16(0x1BE2u + y, a);
	} else {
		FLUSH();
		um_wr16(((((uint32_t) db << 16) | 0x1BE2u) + y) & 0xFFFFFFu, a);
		RELOAD();
	}
	k27e = y;
	// TXA; CLC; ADC #6; TAX
	a = x;
	c = 0;
	ADC16(6);
	x = a;
	// SEP #$20; DEC $8C; BEQ E9C7; LDA $86; LSR; LSR; STA $86; BCS E9C7
	t = (uint8_t) (k8c - 1);
	k8c = (uint16_t) ((k8c & 0xFF00u) | t);
	if (t == 0)
		goto neg_e9c7;
	al = (uint8_t) k86;
	c = (uint8_t) (al & 1);
	al >>= 1;
	c = (uint8_t) (al & 1);
	al >>= 1;
	k86 = (uint16_t) ((k86 & 0xFF00u) | al);
	a = (uint16_t) ((a & 0xFF00u) | al);
	if (c)
		goto neg_e9c7;
	goto neg_loop;
neg_e9bd:
	// SEP #$20; LDA $86; AND #$C0; CMP #$C0; BEQ E9F3
	al = (uint8_t) (k86 & 0xC0);
	a = (uint16_t) ((a & 0xFF00u) | al);
	c = (uint8_t) (al >= 0xC0);
	if (al == 0xC0)
		goto exit_e9f3;
neg_e9c7:
	// REP #$20; LDA $027E; LSR x4; TAY
	a = k27e;
	c = (uint8_t) (a & 1);
	a >>= 1;
	c = (uint8_t) (a & 1);
	a >>= 1;
	c = (uint8_t) (a & 1);
	a >>= 1;
	c = (uint8_t) (a & 1);
	a >>= 1;
	y = a;
	// SEP #$20; LDA $1DE0,Y; AND $87; ORA $88; STA $1DE0,Y
	if ((uint32_t) 0x1DE0u + y < 0x1FFFu) {
		al = (uint8_t) ((R8(0x1DE0u + y) & (k86 >> 8)) | (uint8_t) k88);
		R8(0x1DE0u + y) = al;
	} else {
		uint32_t ea = ((((uint32_t) db << 16) | 0x1DE0u) + y) & 0xFFFFFFu;

		FLUSH();
		al = (uint8_t) ((um_rd8(ea) & (k86 >> 8)) | (uint8_t) k88);
		um_wr8(ea, al);
		RELOAD();
	}
	// LDY #$FFC0; STY $86; STZ $88; LDA $8C; BEQ E9EB; JMP E926
	y = 0xFFC0u;
	k86 = y;
	k88 &= 0xFF00u;
	al = (uint8_t) k8c;
	a = (uint16_t) ((a & 0xFF00u) | al);
	if (al == 0)
		goto exit_rtl;
	goto neg_loop;

	// --- exits -----------------------------------------------------------
exit_e9f3:
	// REP #$30; PLB; RTL (the index registers are 16-bit already)
exit_rtl:
	// REP #$20; PLB; RTL
	rtl = 1;
	goto leave;
exit_rts:
	// 81:E80F / E903: PLB; RTS
	rtl = 0;
leave:
	FLUSH();
#undef FLUSH
#undef RELOAD
	s = (uint16_t) (s + 1);
	db = Z8(s);                                   // PLB
	{
		uint8_t lo, hi;

		s = (uint16_t) (s + 1);
		lo = Z8(s);
		s = (uint16_t) (s + 1);
		hi = Z8(s);
		if (rtl) {
			s = (uint16_t) (s + 1);
			cpu.pb = Z8(s);
		}
		pc = ((uint32_t) cpu.pb << 16) | (uint16_t) (((hi << 8) | lo) + 1);
	}
	cpu.a = a;
	cpu.x = x;
	cpu.y = y;
	cpu.s = s;
	cpu.db = db;
	cpu.n = (uint8_t) (db >> 7);                   // from PLB
	cpu.z = (uint8_t) (db == 0);
	cpu.c = c;
	cpu.v = v;
	cpu.m = 0;
	cpu.xf = 0;
	return pc;
}

// 82:D02B-D4A9, the credits' frame (the ending; docs/wram.md $0080-$0096,
// $1000-$10BF, $7E:C000-CDFF, $0270/$0274): clear the slot table's
// used/loaded bits, step the credits counter, then for every line on screen
// (82:D07E, lines from the table at 82:D4CA) walk its string (82:D298):
// each character finds or takes an OBJ tile slot, copies its glyph into
// $7E:C000 when it is new, and becomes an OAM entry in $1BE0 (as the sprite
// builder's); then (82:D0BE) each run of slots loaded this frame is queued
// for VRAM by 80:8AA4. All of it is short 65816 loops over 96 slots and a
// few dozen characters, a third of every credits frame translated.
//
// One function, three entries, since it stops wherever the original calls
// out of 82:D02B-D4A9: the JSL to 80:89E9 (the music fade, once) and to
// 82:CF98 (the colour fade, every other frame) from 82:D02B, after which
// the translated code comes back in at 82:D07E; and the JSL to 80:8AA4 for
// each upload, after which it comes back in at the slot loop 82:D0BE. Its
// end is the RTL. The direct-page words are in locals and written back at
// every stop, the stack bytes it pushes are written as pushed (they stay in
// work RAM below S), and the flags are the original's at every stop.
#define CR_PB 0x82u

static inline __attribute__((always_inline)) uint16_t CrRom(uint16_t a)
{
	if ((a & 0x8000u) && (a & 0x7FFFu) != 0x7FFFu) {
		const uint8_t *p = um_rombank[CR_PB & 0x3Fu] + (a & 0x7FFFu);

		return (uint16_t) (p[0] | (p[1] << 8));
	}
	return um_rd16(((uint32_t) CR_PB << 16) + a);
}

// 82:D490: slot offset y -> OBJ tile; $80 is left with part of it.
#define CR_TILE(yy) (k80 = (uint16_t) ((((yy) & 4u) << 3) | (((yy) & 0x38u) >> 1)), \
	a = (uint16_t) ((((yy) & 0xC2u) | k80) >> 1))

// The bytes a stack range touches, against the words the routine works on:
// nonzero if [lo, hi] is clear of them all.
static int CrStackClear(unsigned lo, unsigned hi)
{
	static const uint16_t used[][2] = {
		{ 0x0080, 0x0097 }, { 0x0202, 0x0203 }, { 0x0270, 0x0275 }, { 0x027C, 0x027F },
		{ 0x1000, 0x10C7 }, { 0x1BE0, 0x1E1F },
	};
	unsigned i;

	if (lo < 0x0100u || hi > 0x1FFFu)
		return 0;
	for (i = 0; i < sizeof used / sizeof used[0]; ++i)
		if (lo <= used[i][1] && hi >= used[i][0])
			return 0;
	return 1;
}

static uint32_t Credits(int from)
{
	uint16_t a, x, y, s, s0, k80, k82, k84, k86, k90, k94, k96, k27e;
	uint8_t c, v, n, z, db;
	uint32_t pc;

	if (cpu.e || cpu.dflag || cpu.d || cpu.pb != CR_PB)
		return 0;
	if (from != 0 && (cpu.m || cpu.xf || cpu.db != CR_PB))
		return 0;
	// The scan is entered with X a slot position still to do.
	if (from == 2 && (cpu.x >= 0xC0u || (cpu.x & 1u)))
		return 0;
	// The OAM buffer's ends ($027C up, $027E down) as the sprite builder
	// keeps them, so every entry written lies in $1BE0-$1DDF.
	if ((R16(0x027C) & 3u) || (R16(0x027E) & 3u) || R16(0x027E) > 0x200u)
		return 0;
	s = cpu.s;
	// Below S: the line loop's pushes and the string walk's, to S - 12; the
	// upload's, to S - 11. Above: the RTL's return, S + 4.
	if (!CrStackClear((unsigned) s - 16u, (unsigned) s + 4u))
		return 0;
	a = cpu.a;
	x = cpu.x;
	y = cpu.y;
	c = cpu.c;
	v = cpu.v;
	n = cpu.n;
	z = cpu.z;
	db = cpu.db;
	k80 = R16(0x80);
	k82 = R16(0x82);
	k84 = R16(0x84);
	k86 = R16(0x86);
	k90 = R16(0x90);
	k94 = R16(0x94);
	k96 = R16(0x96);
	k27e = R16(0x027E);
	if (from == 1)
		goto d07e;
	if (from == 2)
		goto d0be;

	// D02B REP #$30; PHB; PHK; PLB
	R8(s) = db;
	R8(s - 1u) = CR_PB;
	s = (uint16_t) (s - 1u);
	db = CR_PB;
	// D030 LDX #$00BE; LDA $1000,X; AND #$3FFF; STA $1000,X; DEX; DEX; BPL
	for (x = 0xBEu; x != 0; x = (uint16_t) (x - 2u))
		R8(0x1001u + x) &= 0x3Fu;
	R8(0x1001u) &= 0x3Fu;
	a = R16(0x1000);
	x = 0xFFFEu;
	// D040 LDA $0274; CLC; ADC #$0080; TAY; EOR $0274; STY $0274;
	// AND #$FF00; BEQ D07E
	{
		uint16_t t = R16(0x0274);

		a = t;
		c = 0;
		ADC16(0x0080u);
		y = a;
		a = (uint16_t) ((a ^ t) & 0xFF00u);
		W16(0x0274, y);
		if (a == 0)
			goto d07e;
	}
	// D053 INC $0270; LDA $0270; CMP #$0D00; BCC D07E; BNE D06B
	a = (uint16_t) (R16(0x0270) + 1u);
	W16(0x0270, a);
	c = (uint8_t) (a >= 0x0D00u);
	if (!c)
		goto d07e;
	if (a == 0x0D00u) {
		// D060 PHB; JSL 80:89E9
		R8(s) = db;
		R8(s - 1u) = CR_PB;
		R8(s - 2u) = 0xD0;
		R8(s - 3u) = 0x64;
		s = (uint16_t) (s - 4u);
		n = 0;
		z = 1;
		cpu.pb = 0x80;
		pc = 0x8089E9u;
		goto leave;
	}
	// D06B CMP #$0D78; BCC D076; LDA #$8000; TSB $0202
	c = (uint8_t) (a >= 0x0D78u);
	if (c) {
		uint16_t m = R16(0x0202);

		a = 0x8000u;
		n = 1;
		z = (uint8_t) ((m & a) == 0);
		W16(0x0202, m | a);
	} else {
		n = (uint8_t) (((uint16_t) (a - 0x0D78u)) >> 15);
		z = 0;
	}
	// D076 PHB; JSL 82:CF98
	R8(s) = db;
	R8(s - 1u) = CR_PB;
	R8(s - 2u) = 0xD0;
	R8(s - 3u) = 0x7A;
	s = (uint16_t) (s - 4u);
	pc = 0x82CF98u;
	goto leave;

d07e:
	// D07E LDA #$FFFF; STA $96; LDX #$FFFC; LDA #$0000; SEC; SBC $0270
	k96 = 0xFFFFu;
	x = 0xFFFCu;
	a = 0;
	c = 1;
	SBC16(R16(0x0270));
	// D08D INC $96; INX x4; CLC; ADC $D4CA,X; BMI D08D
	do {
		k96 = (uint16_t) (k96 + 1u);
		x = (uint16_t) (x + 4u);
		c = 0;
		ADC16(CrRom((uint16_t) (0xD4CAu + x)));
	} while (a & 0x8000u);
	// D099 PHX; PHA; LDY $D4CC,X; JSR D298 ... REP #$30; PLA; PLX
	for (;;) {
		uint16_t la = a, lx = x;

		R8(s) = (uint8_t) (x >> 8);
		R8(s - 1u) = (uint8_t) x;
		R8(s - 2u) = (uint8_t) (a >> 8);
		R8(s - 3u) = (uint8_t) a;
		y = CrRom((uint16_t) (0xD4CCu + x));
		R8(s - 4u) = 0xD0;
		R8(s - 5u) = 0xA0;
		s = (uint16_t) (s - 6u);

		// --- D298: one line, y position A, string at Y ------------------
		// STZ $84; STA $86; STY $90; LDA $96; AND #7; XBA; LSR; LSR; STA $94
		k84 = 0;
		k86 = a;
		k90 = y;
		k94 = (uint16_t) ((k96 & 7u) << 6);
		c = 0;
		for (;;) {
			uint8_t al;

			// D2A8 LDX $90; D2AA LDA $0000,X; BEQ D2C7; INX; INX; STX $90; TAY; BPL D2E4
			x = k90;
		d2aa:
			a = CrRom(x);
			if (a == 0)
				break;                         // D2C7 RTS
			x = (uint16_t) (x + 2u);
			k90 = x;
			y = a;
			if (a & 0x8000u) {
				// AND #$7FFF; EOR #$4000; SEC; SBC #$4000; CLC; ADC $84; STA $84; BRA D2AA
				a = (uint16_t) ((a & 0x7FFFu) ^ 0x4000u);
				c = 1;
				SBC16(0x4000u);
				c = 0;
				ADC16(k84);
				k84 = a;
				goto d2aa;
			}
			// D2E4 STA $82; BIT #$0080; BEQ D2EE; JMP D377
			k82 = a;
			// LDX $94; LDA $7ECC00,X; TAY; SEP #$30 (Y's high byte goes)
			x = k94;
			y = (uint16_t) (R16(0xCC00u + x) & 0xFFu);
			al = (uint8_t) k82;
			if (!(k82 & 0x80u)) {
				int hit = 1;

				// 8x8. D2F7 LDA $82; CMP $1000,Y; BEQ D2C8; then Y = 2..$BE
				if (al != R8(0x1000u + y)) {
					for (y = 2; y < 0xC0u; y = (uint16_t) (y + 2u))
						if (al == R8(0x1000u + y))
							break;
					hit = y < 0xC0u;
				}
				if (hit) {
					// D2C8 REP #$30; LDA $1000,Y; ORA #$8000; STA $1000,Y;
					// LDX $94; TYA; STA $7ECC00,X; JSR D490; TAY
					R8(0x1001u + y) |= 0x80u;
					W16(0xCC00u + x, y);
					R8(s) = 0xD2;
					R8(s - 1u) = 0xDC;
					CR_TILE(y);
					y = a;
				} else {
					// D30B REP #$30; the first slot from 2 not used this frame
					for (y = 2;; y = (uint16_t) (y + 2u)) {
						if (y >= 0xC0u) {
							// D315 BCS D315: no slot, the original stops here
							a = R16(0x10BE);
							x = (uint16_t) (k94 & 0xFFu);
							n = 0;
							z = 1;
							c = 1;
							pc = 0x82D315u;
							goto leave;
						}
						if (!(R8(0x1001u + y) & 0x80u))
							break;
					}
					// D31C LDA $82; ORA #$C000; STA $1000,Y; LDX $94; TYA;
					// STA $7ECC00,X; JSR D490; PHA
					W16(0x1000u + y, k82 | 0xC000u);
					W16(0xCC00u + x, y);
					R8(s) = 0xD3;
					R8(s - 1u) = 0x2D;
					CR_TILE(y);
					R8(s) = (uint8_t) (a >> 8);
					R8(s - 1u) = (uint8_t) a;
					// glyph: 32 bytes, $9B:8CAA + code * 32 -> $7E:C000 + tile * 32
					// (PHB; MVN; PLB; PLY)
					R8(s - 2u) = db;
					memcpy(&um_wram[(uint16_t) (0xC000u + a * 32u)],
					       um_rombank[0x1Bu] + ((0x8CAAu + (k82 & 0x7Fu) * 32u) & 0x7FFFu), 32);
					y = a;
					c = 0;
					v = 0;
					{
						// the two address sums' carries and overflows:
						// ADC #$C000 (tile * 32 + $C000) then ADC #$8CAA
						uint16_t t = (uint16_t) ((k82 & 0x7Fu) << 5);

						a = t;
						ADC16(0x8CAAu);
					}
				}
			} else {
				int hit = 1;

				// 16x16. D380 LDA $82; CMP $1000,Y; BEQ D352; then Y = $B8 .. 8 by 8
				if (al != R8(0x1000u + y)) {
					for (y = 0xB8u; y != 0; y = (uint16_t) (y - 8u))
						if (al == R8(0x1000u + y))
							break;
					hit = y != 0;
				}
				if (hit) {
					// D352 REP #$30; LDA $1000,Y; ORA #$8000; STA $1000,Y;
					// ORA #$00FF; STA $1002,Y/$1004,Y/$1006,Y; LDX $94; TYA;
					// STA $7ECC00,X; JSR D490; TAY
					a = (uint16_t) (R16(0x1000u + y) | 0x8000u);
					W16(0x1000u + y, a);
					a |= 0x00FFu;
					W16(0x1002u + y, a);
					W16(0x1004u + y, a);
					W16(0x1006u + y, a);
					W16(0xCC00u + x, y);
					R8(s) = 0xD3;
					R8(s - 1u) = 0x72;
					CR_TILE(y);
					y = a;
				} else {
					// D398 REP #$30; LDY #$00C0; the highest group of four free
					for (y = 0xC0u;;) {
						y = (uint16_t) (y - 8u);
						if (y == 0) {
							// D3A2 BEQ D3A2: no group, the original stops here
							// (Y still the last group tried, 8)
							a = 0;
							y = 8;
							x = (uint16_t) (k94 & 0xFFu);
							n = 0;
							z = 1;
							c = 1;
							v = 0;
							pc = 0x82D3A2u;
							goto leave;
						}
						if (!((R8(0x1001u + y) | R8(0x1003u + y) | R8(0x1005u + y) | R8(0x1007u + y)) & 0x80u))
							break;
					}
					// D3B3 LDA $82; ORA #$C000; STA $1000,Y; LDA #$C0FF;
					// STA $1002,Y/$1004,Y/$1006,Y; LDX $94; TYA; STA $7ECC00,X;
					// JSR D490; PHA
					W16(0x1000u + y, k82 | 0xC000u);
					W16(0x1002u + y, 0xC0FFu);
					W16(0x1004u + y, 0xC0FFu);
					W16(0x1006u + y, 0xC0FFu);
					W16(0xCC00u + x, y);
					R8(s) = 0xD3;
					R8(s - 1u) = 0xD0;
					CR_TILE(y);
					R8(s) = (uint8_t) (a >> 8);
					R8(s - 1u) = (uint8_t) a;
					// glyph: 2 x 64 bytes, $95:8000 + code * 128 -> $7E:C000 +
					// tile * 32 and $200 further (PHB; MVN; ...; MVN; PLB; PLY)
					R8(s - 2u) = db;
					{
						const uint8_t *src = um_rombank[0x15u] + (((k82 & 0x7Fu) << 7) & 0x7FFFu);
						uint16_t dst = (uint16_t) (0xC000u + a * 32u);

						memcpy(&um_wram[dst], src, 64);
						memcpy(&um_wram[(uint16_t) (dst + 0x200u)], src + 64, 64);
						y = a;
						// TYA; CLC; ADC #$01C0 last set C and V
						a = (uint16_t) (dst + 64u);
						c = 0;
						ADC16(0x01C0u);
					}
				}
			}

			// D3FC TYA; ORA #$3E00; STA $80; LDA $027C; CMP $027E; BCS D461
			k80 = (uint16_t) (y | 0x3E00u);
			if (R16(0x027C) < k27e) {
				uint16_t w;

				// LDA $027E; SEC; SBC #4; STA $027E; TAX
				a = k27e;
				c = 1;
				SBC16(4u);
				k27e = a;
				x = a;
				// LDA $86; SEC; SBC #$000C; AND #$00FF; XBA; ORA $84; STA $1BE0,X
				a = k86;
				c = 1;
				SBC16(0x000Cu);
				w = (uint16_t) (((a & 0xFFu) << 8) | k84);
				W16(0x1BE0u + x, w);
				W16(0x1BE2u + x, k80);
				// LDA $82; CMP #3; BCS; LDA $1BE0,X; SEC; SBC #$0604; STA $1BE0,X
				if (k82 < 3u) {
					a = w;
					c = 1;
					SBC16(0x0604u);
					W16(0x1BE0u + x, a);
				}
				// D43A TXA; LSR x4; TAY; TXA; LSR; AND #6; TAX;
				// LDA $82; EOR #$80; AND #$80; ASL; XBA; DEC; AND $D488,X; STA $80;
				// LDA $1DE0,Y; AND $D480,X; ORA $80; STA $1DE0,Y
				y = (uint16_t) (x >> 4);
				x = (uint16_t) ((x >> 1) & 6u);
				k80 = (k82 & 0x80u) ? CrRom((uint16_t) (0xD488u + x)) : 0;
				W16(0x1DE0u + y, (uint16_t) ((R16(0x1DE0u + y) & CrRom((uint16_t) (0xD480u + x))) | k80));
			}
			// D461 LDA $82; CMP #3; BCC D479; AND #$80; ASL; XBA; DEC; AND #4;
			// EOR #$E; CLC; ADC $84; STA $84
			if (k82 >= 3u) {
				a = (k82 & 0x80u) ? 0x0Eu : 0x0Au;
				c = 0;
				ADC16(k84);
				k84 = a;
			}
			// D479 INC $94; INC $94; JMP D2A8
			k94 = (uint16_t) (k94 + 2u);
		}
		s = (uint16_t) (s + 6u);           // the RTS, PLA and PLX
		a = la;
		x = lx;

		// D0A5 INC $96; INX x4; CLC; ADC $D4CA,X; CMP #$00EC; BCC D099
		k96 = (uint16_t) (k96 + 1u);
		x = (uint16_t) (x + 4u);
		c = 0;
		ADC16(CrRom((uint16_t) (0xD4CAu + x)));
		c = (uint8_t) (a >= 0x00ECu);
		if (c)
			break;
	}
	// D0B4 PHK; PLB; LDA #$FFFF; STA $80; LDX #$0000
	R8(s) = CR_PB;
	db = CR_PB;
	k80 = 0xFFFFu;
	x = 0;

d0be:
	// D0BE LDY $D118,X; LDA $1000,Y; BIT #$4000; BEQ D0D4; LDA $80; BPL D0D7;
	// LDA $D1D8,X; STA $80; BRA D0D7 / D0D4 JSR D0E3; D0D7 INX; INX;
	// CPX #$00C0; BCC D0BE
	for (; x < 0xC0u; x = (uint16_t) (x + 2u)) {
		y = CrRom((uint16_t) (0xD118u + x));
		if (R8(0x1001u + y) & 0x40u) {
			a = k80;
			if (a & 0x8000u) {
				a = CrRom((uint16_t) (0xD1D8u + x));
				k80 = a;
			}
		} else {
			R8(s) = 0xD0;
			R8(s - 1u) = 0xD6;
			a = k80;
			if (!(a & 0x8000u)) {
				s0 = (uint16_t) (s - 2u);
				goto upload;
			}
		}
	}
	c = 1;
	// D0DE JSR D0E3
	R8(s) = 0xD0;
	R8(s - 1u) = 0xE0;
	a = k80;
	if (!(a & 0x8000u)) {
		s0 = (uint16_t) (s - 2u);
		goto upload;
	}
	// D0E1 PLB; D0E2 RTL
	s = (uint16_t) (s + 1u);
	db = R8(s);
	n = (uint8_t) (db >> 7);
	z = (uint8_t) (db == 0);
	{
		uint8_t lo = R8((uint16_t) (s + 1u)), hi = R8((uint16_t) (s + 2u));

		cpu.pb = R8((uint16_t) (s + 3u));
		s = (uint16_t) (s + 3u);
		pc = ((uint32_t) cpu.pb << 16) | (uint16_t) (((hi << 8) | lo) + 1u);
	}
	goto leave;

upload:
	// D0E3 REP #$30; LDA $80; BMI (not taken); PHX; DEX; DEX; LDY $D1D8,X;
	// PHY; LDY #$007E; PHY; ASL; ASL; ASL; TAX; ASL; PHA; LDA $05,S;
	// SEC; SBC $80; INC; INC; ASL x4; TAY; PLA; CLC; ADC #$C000;
	// JSL 80:8AA4
	{
		uint16_t end;

		R8(s0) = (uint8_t) (x >> 8);
		R8(s0 - 1u) = (uint8_t) x;
		x = (uint16_t) (x - 2u);
		end = CrRom((uint16_t) (0xD1D8u + x));
		R8(s0 - 2u) = (uint8_t) (end >> 8);
		R8(s0 - 3u) = (uint8_t) end;
		R8(s0 - 4u) = 0x00;
		R8(s0 - 5u) = 0x7E;
		x = (uint16_t) (k80 << 3);
		a = end;
		c = 1;
		SBC16(k80);
		y = (uint16_t) ((uint16_t) (a + 2u) << 4);
		a = (uint16_t) (k80 << 4);
		c = 0;
		ADC16(0xC000u);
		n = (uint8_t) (a >> 15);
		z = (uint8_t) (a == 0);
		R8(s0 - 6u) = CR_PB;                   // the PHA's bytes, then the JSL's
		R8(s0 - 7u) = 0xD1;
		R8(s0 - 8u) = 0x0E;
		s = (uint16_t) (s0 - 9u);
		cpu.pb = 0x80;
		pc = 0x808AA4u;
	}

leave:
	W16(0x80, k80);
	W16(0x82, k82);
	W16(0x84, k84);
	W16(0x86, k86);
	W16(0x90, k90);
	W16(0x94, k94);
	W16(0x96, k96);
	W16(0x027E, k27e);
	cpu.a = a;
	cpu.x = x;
	cpu.y = y;
	cpu.s = s;
	cpu.db = db;
	cpu.n = n;
	cpu.z = z;
	cpu.c = c;
	cpu.v = v;
	cpu.m = 0;
	cpu.xf = 0;
	return pc;
}

uint32_t um_hand_02D02B(void)
{
	return Credits(0);
}

// 80:EF41, the title's menu (docs/disasm.md "Menu"), once a frame while
// the title shows. Not hand-written: it declines, after one thing the port
// adds (DIFFERENCES.md, the owner's request of 2026-11-28). The menu takes
// an item on Start or A, $1080 in the new presses $0244 (80:EFA2); B or X
// ($8000, the Loopy's A and D) newly pressed counts as A as well, so every
// face button takes it. The translated code reads $0244 from memory right
// after (80:EF49).
uint32_t um_hand_00EF41(void)
{
	uint16_t p = R16(0x0244);

	if (p & 0x8000u)
		W16(0x0244, p | 0x0080u);
	return 0;
}

// A REPLAY menu is up: from its shell's start (82:AB2A, which all three
// entries reach) to its teardown (82:AC85, after the menu's body and after
// the save-RAM error that skips it). Cleared at reset too (run.c).
int um_replay_menu;

uint32_t um_hand_02AB2A(void)
{
	um_replay_menu = 1;
	return 0;
}

uint32_t um_hand_02AC85(void)
{
	um_replay_menu = 0;
	return 0;
}

uint32_t um_hand_02D07E(void)
{
	return Credits(1);
}

uint32_t um_hand_02D0BE(void)
{
	return Credits(2);
}

#ifdef UM_HOST
#include <stdio.h>
#include <stdlib.h>

// UM_HAND_CHECK=1: each call is run by the interpreter as well, from the
// same state, until the PC leaves [lo, hi] (banks folded): the registers,
// flags, PC and work RAM must agree with the hand-written result.
unsigned long um_hand_checks, um_hand_mismatches;

uint32_t um_hand_checked(uint32_t (*fn)(void), uint32_t lo, uint32_t hi, const char *name)
{
	static int want = -1;
	static uint8_t before[UM_WRAM_SIZE], ref[UM_WRAM_SIZE];
	um_cpu_t c0, cref;
	uint32_t pc, r;
	unsigned long n, ic;

	if (want < 0)
		want = getenv("UM_HAND_CHECK") != NULL;
	if (!want)
		return fn();
	c0 = cpu;
	memcpy(before, um_wram, sizeof before);
	ic = um_interp_count;
	pc = ((uint32_t) cpu.pb << 16) | (lo & 0xFFFFu);
	for (n = 0; n < 10000000ul; ++n) {
		pc = um_interp_step(pc);
		if ((pc & UM_EXIT_MASK) || (pc & 0x7FFFFFu) < lo || (pc & 0x7FFFFFu) > hi)
			break;
	}
	cref = cpu;
	memcpy(ref, um_wram, sizeof ref);
	cpu = c0;
	memcpy(um_wram, before, sizeof before);
	um_interp_count = ic;
	r = fn();
	if (!r) {
		// Refused: the translated code runs it from the state as it was.
		return 0;
	}
	++um_hand_checks;
	if (r != pc || cpu.a != cref.a || cpu.x != cref.x || cpu.y != cref.y || cpu.s != cref.s ||
	    cpu.db != cref.db || cpu.pb != cref.pb || cpu.n != cref.n || cpu.z != cref.z ||
	    cpu.c != cref.c || cpu.v != cref.v || cpu.m != cref.m || cpu.xf != cref.xf ||
	    memcmp(um_wram, ref, sizeof ref) != 0) {
		if (++um_hand_mismatches <= 5) {
			unsigned i;

			fprintf(stderr, "hand %s frame %lu: pc %06X/%06X A %04X/%04X X %04X/%04X Y %04X/%04X "
			        "S %04X/%04X DB %02X/%02X PB %02X/%02X NZCV %u%u%u%u/%u%u%u%u M %u/%u\n",
			        name, um_frame, (unsigned) r, (unsigned) pc, cpu.a, cref.a, cpu.x, cref.x,
			        cpu.y, cref.y, cpu.s, cref.s, cpu.db, cref.db, cpu.pb, cref.pb,
			        cpu.n, cpu.z, cpu.c, cpu.v, cref.n, cref.z, cref.c, cref.v, cpu.m, cref.m);
			for (i = 0; i < UM_WRAM_SIZE; ++i)
				if (um_wram[i] != ref[i]) {
					fprintf(stderr, "  first RAM difference at %05X: %02X, interpreter %02X\n",
					        i, um_wram[i], ref[i]);
					break;
				}
		}
	}
	return r;
}
#endif
