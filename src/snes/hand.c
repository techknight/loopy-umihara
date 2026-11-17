// Umihara Kawase for the Casio Loopy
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
