// Umihara Kawase for the Casio Loopy
// Copyright (C) 2026 Derek Quenneville
// SPDX-License-Identifier: GPL-2.0-or-later
//
// SNES I/O for the translated game code: the PPU's memory ports and
// registers (kept as state for the renderer), DMA, the arithmetic registers,
// joypad, and the APU ports. Behaviour is the hardware's as documented for
// SNES emulation; where the game's use of a register is still unread, the
// model is the plain one and the trace comparison against the original
// (docs/port-design.md) is what shows it is enough.

#include <string.h>

#include "snes/apu.h"
#include "snes/bus.h"
#include "snes/io.h"
#include "snes/run.h"

um_ppu_t um_ppu;
um_io_t um_io;
uint32_t um_vram_dirty[8];

// 1 << n for the dirty page bits: a variable shift is a libgcc call on the
// SH-1, a table load is not.
static const uint32_t bit32[32] = {
	1u << 0, 1u << 1, 1u << 2, 1u << 3, 1u << 4, 1u << 5, 1u << 6, 1u << 7,
	1u << 8, 1u << 9, 1u << 10, 1u << 11, 1u << 12, 1u << 13, 1u << 14, 1u << 15,
	1u << 16, 1u << 17, 1u << 18, 1u << 19, 1u << 20, 1u << 21, 1u << 22, 1u << 23,
	1u << 24, 1u << 25, 1u << 26, 1u << 27, 1u << 28, 1u << 29, 1u << 30, 1u << 31,
};

// Renderer support (io.h um_vram_dirty): mark the 256-byte pages of `words`
// VRAM words from word address `a`. Nothing the game reads depends on it.
static void MarkVram(uint32_t a, uint32_t words)
{
	uint32_t p, last;

	if (!words)
		return;
	a &= 0x7FFFu;
	if (a + words > 0x8000u || words >= 0x8000u) {
		memset(um_vram_dirty, 0xFF, sizeof um_vram_dirty);
		return;
	}
	last = (a + words - 1u) >> 7;
	for (p = a >> 7; p <= last; ++p)
		um_vram_dirty[p >> 5] |= bit32[p & 31u];
}

// --- PPU -------------------------------------------------------------------

// $2115 decoded when it is written (VmainSet below) rather than on every
// byte: the address step, and which of $2118/$2119 advances the address.
static uint16_t vram_step = 1;
static int vram_inc_high;
// The page VramWrite marked dirty last. One bit covers 128 words, and an
// upload walks addresses in order, so without this the same bit is set
// again for every byte of the page.
static unsigned vram_page = ~0u;

static void VmainSet(uint8_t v)
{
	static const uint16_t steps[4] = { 1, 32, 128, 128 };

	vram_step = steps[v & 3];
	vram_inc_high = (v & 0x80) != 0;
}

void um_vram_dirty_taken(void)
{
	vram_page = ~0u;
}

static void VramWrite(uint8_t v, int high)
{
	uint16_t addr = (uint16_t) (um_ppu.vram_addr & 0x7FFF);
	unsigned page = addr >> 7;

	um_ppu.vram[(uint32_t) addr * 2u + (unsigned) high] = v;
	if (page != vram_page) {
		vram_page = page;
		um_vram_dirty[page >> 5] |= bit32[page & 31u];
	}
	// $2115 bit 7: increment after the high byte ($2119) instead of the low.
	if (vram_inc_high == (high != 0))
		um_ppu.vram_addr = (uint16_t) (um_ppu.vram_addr + vram_step);
}

// COLDATA ($2132): bits 5-7 pick which of red, green, blue take bits 0-4.
__attribute__((noinline)) static void Coldata(uint8_t v)
{
	if (v & 0x20)
		um_ppu.coldata[0] = v & 31;
	if (v & 0x40)
		um_ppu.coldata[1] = v & 31;
	if (v & 0x80)
		um_ppu.coldata[2] = v & 31;
}

UM_RAMFN static void PpuWrite(uint8_t r, uint8_t v)
{
	um_ppu.reg[r] = v;
	switch (r) {
	case 0x02:
		um_ppu.oam_addr = (uint16_t) ((um_ppu.oam_addr & 0x100) | v);
		um_ppu.oam_reload = um_ppu.oam_addr;
		break;
	case 0x03:
		um_ppu.oam_addr = (uint16_t) ((um_ppu.oam_addr & 0xFF) | ((v & 1) << 8));
		um_ppu.oam_reload = um_ppu.oam_addr;
		break;
	case 0x04: {
		uint16_t a = (uint16_t) ((um_ppu.oam_addr << 1) | um_ppu.oam_half);

		if (a < 0x200)
			um_ppu.oam[a] = v;
		else
			um_ppu.oam[0x200 + (a & 0x1F)] = v;
		um_ppu.oam_half ^= 1;
		if (!um_ppu.oam_half)
			um_ppu.oam_addr = (uint16_t) ((um_ppu.oam_addr + 1) & 0x1FF);
		break;
	}
	case 0x0D: case 0x0E: case 0x0F: case 0x10:
	case 0x11: case 0x12: case 0x13: case 0x14: {
		// BG scroll: two writes each, through the shared latch.
		unsigned idx = r - 0x0D;
		uint16_t *s = &um_ppu.scroll[idx];

		if (idx & 1) {
			*s = (uint16_t) (((unsigned) v << 8) | um_ppu.scroll_latch);
			*s &= 0x3FF;
		} else {
			*s = (uint16_t) (((unsigned) v << 8) | (um_ppu.scroll_latch & ~7u) |
			                 (um_ppu.bghofs_latch & 7u));
			*s &= 0x3FF;
			um_ppu.bghofs_latch = v;
		}
		um_ppu.scroll_latch = v;
		break;
	}
	case 0x15:
		VmainSet(v);
		break;
	case 0x16:
		um_ppu.vram_addr = (uint16_t) ((um_ppu.vram_addr & 0xFF00) | v);
		break;
	case 0x17:
		um_ppu.vram_addr = (uint16_t) ((um_ppu.vram_addr & 0x00FF) | ((unsigned) v << 8));
		break;
	case 0x18:
		VramWrite(v, 0);
		break;
	case 0x19:
		VramWrite(v, 1);
		break;
	case 0x1B:
		um_ppu.m7a = (int16_t) (((unsigned) v << 8) | um_ppu.m7_latch);
		um_ppu.m7_latch = v;
		um_ppu.m7b = (int8_t) v;   // the high byte latched also feeds B
		break;
	case 0x1C:
		um_ppu.m7b = (int8_t) v;
		um_ppu.m7_latch = v;
		break;
	case 0x21:
		um_ppu.cg_addr = (uint16_t) ((unsigned) v << 1);
		break;
	case 0x22:
		// Colours are 15-bit: the second byte of each keeps 7 bits.
		um_ppu.cgram[um_ppu.cg_addr & 0x1FF] = (um_ppu.cg_addr & 1) ? (uint8_t) (v & 0x7F) : v;
		um_ppu.cg_addr = (uint16_t) ((um_ppu.cg_addr + 1) & 0x1FF);
		++um_ppu.cg_writes;
		break;
	default:
		// Out of the jump table, and out of work RAM: the game writes
		// $2132 on one screen (82:DC88).
		if (r == 0x32)
			Coldata(v);
		break;
	}
}

// The translated code's writes to a known $2100-$213F address (no bus
// decode): the same effect as um_io_wr.
UM_ONCHIP_FN void um_ppu_wr(uint8_t r, uint8_t v)
{
	PpuWrite(r, v);
}

// $2118/$2119 (high = 1 for $2119), the same effect as PpuWrite for those
// registers: the register byte first (DmaFast reads it back), then the VRAM
// byte. The register switch is skipped.
UM_ONCHIP_FN void um_vram_wr(uint8_t v, int high)
{
	um_ppu.reg[0x18 + high] = v;
	VramWrite(v, high);
}

static uint8_t PpuRead(uint8_t r)
{
	int32_t mul;

	switch (r) {
	case 0x34: case 0x35: case 0x36:
		// Constant shifts (a variable one is a libgcc call on the SH-1).
		mul = (int32_t) um_ppu.m7a * (int32_t) um_ppu.m7b;
		return (uint8_t) (r == 0x34 ? mul : r == 0x35 ? mul >> 8 : mul >> 16);
	case 0x37:
		return 0;
	case 0x3C: case 0x3D:
		return 0;
	case 0x3F:
		return 0x03;
	default:
		return 0;
	}
}

// --- DMA ($420B) -------------------------------------------------------------

#ifdef UM_HOST
unsigned long um_stat_dma_bytes, um_stat_io_wr, um_stat_rd_slow;
#ifdef UM_HOST
unsigned long um_stat_io_by_addr[0x10000];
#endif
#endif

// Fast paths for the transfers the game makes every frame (80:81C6 OAM,
// 80:83EC VRAM queue, 80:837E CGRAM): the same register effects as the
// byte-by-byte loop below, without the bus decode per byte. Returns 0 when
// the channel is not one of these shapes.
static int DmaFast(uint8_t *c)
{
	uint8_t ctrl = c[0];
	uint8_t bbus = c[1];
	uint32_t src = ((uint32_t) c[4] << 16) | ((uint32_t) c[3] << 8) | c[2];
	uint32_t count = ((uint32_t) c[6] << 8) | c[5];
	uint32_t n;
	const uint8_t *p;

	if (count == 0)
		count = 0x10000;
	// A->B, incrementing source, source inside one bank's work RAM or ROM.
	if (ctrl & 0x8A)
		return 0;
	if (((src & 0xFFFF) + count) > 0x10000)
		return 0;
	if ((src & 0x40E000u) == 0 && (src & 0xFFFF) + count <= 0x2000) {
		p = um_wram + (src & 0x1FFF);
	} else if (((src >> 17) & 0x7F) == 0x3F) {
		p = um_wram + (src & 0x1FFFF);
	} else if ((src & 0x408000u) == 0x008000u) {
		uint32_t o = ((((src >> 16) & 0x3F) << 15) | (src & 0x7FFF)) & UM_ROM_MASK;

		if (o + count > 0x100000u)
			return 0;
		p = um_rom + o;
	} else {
		return 0;
	}

	if ((ctrl & 7) == 0 && bbus == 0x04) {          // OAM data
		n = 0;
		// Starting on a whole entry with every byte below $220: one copy,
		// then the address and half-byte flag as the loop leaves them. The
		// loop's high-table mapping ($200 + a & $1F) is the identity below
		// $220, and the game's upload is 544 bytes from 0 (80:81C6).
		if (!um_ppu.oam_half && ((uint32_t) um_ppu.oam_addr << 1) + count <= 0x220u) {
			memcpy(um_ppu.oam + ((uint32_t) um_ppu.oam_addr << 1), p, count);
			um_ppu.oam_addr = (uint16_t) ((um_ppu.oam_addr + (count >> 1)) & 0x1FF);
			um_ppu.oam_half = (uint8_t) (count & 1);
			n = count;
		}
		for (; n < count; ++n) {
			uint16_t a = (uint16_t) ((um_ppu.oam_addr << 1) | um_ppu.oam_half);

			if (a < 0x200)
				um_ppu.oam[a] = p[n];
			else
				um_ppu.oam[0x200 + (a & 0x1F)] = p[n];
			um_ppu.oam_half ^= 1;
			if (!um_ppu.oam_half)
				um_ppu.oam_addr = (uint16_t) ((um_ppu.oam_addr + 1) & 0x1FF);
		}
		um_ppu.reg[0x04] = p[count - 1];
	} else if ((ctrl & 7) == 0 && bbus == 0x22) {   // CGRAM data
		for (n = 0; n < count; ++n) {
			um_ppu.cgram[um_ppu.cg_addr & 0x1FF] = (um_ppu.cg_addr & 1) ? (uint8_t) (p[n] & 0x7F) : p[n];
			um_ppu.cg_addr = (uint16_t) ((um_ppu.cg_addr + 1) & 0x1FF);
		}
		um_ppu.cg_writes += count;
		um_ppu.reg[0x22] = p[count - 1];
	} else if ((ctrl & 7) == 1 && bbus == 0x18 && um_ppu.reg[0x15] == 0x80) {
		// VRAM word pairs, address +1 after each high byte.
		MarkVram(um_ppu.vram_addr, (count + 1u) >> 1);
		n = 0;
		// Word pairs are stored low byte first, as they come: one copy when
		// the words do not wrap past $7FFF.
		if (((uint32_t) um_ppu.vram_addr & 0x7FFFu) + (count >> 1) <= 0x8000u) {
			memcpy(um_ppu.vram + (((uint32_t) um_ppu.vram_addr & 0x7FFFu) << 1), p, count & ~1u);
			um_ppu.vram_addr = (uint16_t) (um_ppu.vram_addr + (count >> 1));
			n = count & ~1u;
		}
		for (; n + 1 < count; n += 2) {
			uint32_t a = um_ppu.vram_addr & 0x7FFFu;

			um_ppu.vram[a * 2u] = p[n];
			um_ppu.vram[a * 2u + 1u] = p[n + 1];
			um_ppu.vram_addr = (uint16_t) (um_ppu.vram_addr + 1);
		}
		if (count & 1) {
			um_ppu.vram[(um_ppu.vram_addr & 0x7FFFu) * 2u] = p[count - 1];
			um_ppu.reg[0x18] = p[count - 1];
			if (count > 1)
				um_ppu.reg[0x19] = p[count - 2];
		} else {
			um_ppu.reg[0x18] = p[count - 2];
			um_ppu.reg[0x19] = p[count - 1];
		}
	} else {
		return 0;
	}
#ifdef UM_HOST
	um_stat_dma_bytes += count;
#endif
	src = (src & 0xFF0000) | ((src + count) & 0xFFFF);
	c[2] = (uint8_t) src;
	c[3] = (uint8_t) (src >> 8);
	c[5] = 0;
	c[6] = 0;
	return 1;
}

static void DmaRun(uint8_t channels)
{
	static const uint8_t mode_len[8] = { 1, 2, 2, 4, 4, 4, 2, 4 };
	static const uint8_t mode_ofs[8][4] = {
		{ 0, 0, 0, 0 }, { 0, 1, 0, 1 }, { 0, 0, 0, 0 }, { 0, 0, 1, 1 },
		{ 0, 1, 2, 3 }, { 0, 1, 0, 1 }, { 0, 0, 0, 0 }, { 0, 0, 1, 1 },
	};
	unsigned ch, bits = channels;

	// The channel's bit by shifting the set down one place a channel: the
	// SH-1 shifts by a variable count only through a libgcc call, which
	// this loop made 8 times a DMA start (1% of the console's time).
	for (ch = 0; ch < 8; ++ch, bits >>= 1) {
		uint8_t *c = um_io.dma[ch];
		uint8_t ctrl;
		uint32_t src;
		uint32_t count;
		uint8_t bbus;
		unsigned k = 0;

		if (!(bits & 1u))
			continue;
		if (DmaFast(c))
			continue;
		ctrl = c[0];
		bbus = c[1];
		src = ((uint32_t) c[4] << 16) | ((uint32_t) c[3] << 8) | c[2];
		count = ((uint32_t) c[6] << 8) | c[5];
		if (count == 0)
			count = 0x10000;
		while (count) {
			uint16_t port = (uint16_t) (0x2100 | (uint8_t) (bbus + mode_ofs[ctrl & 7][k]));

			if (ctrl & 0x80)
				um_wr8(src, um_io_rd(port));
			else
				um_io_wr(port, um_rd8(src));
			if (!(ctrl & 0x08)) {
				uint16_t s16 = (uint16_t) (src & 0xFFFF);

				s16 = (uint16_t) ((ctrl & 0x02) ? s16 - 1 : s16 + 1);
				src = (src & 0xFF0000) | s16;
			}
			k = (k + 1) % mode_len[ctrl & 7];
			--count;
		}
		c[2] = (uint8_t) src;
		c[3] = (uint8_t) (src >> 8);
		c[5] = 0;
		c[6] = 0;
	}
}

// --- APU ports -----------------------------------------------------------------
//
// The game's upload and command routines (bank $9D) are replaced by
// src/snes/apu.c; outside them only $2143 is read (80:892F, 80:8984,
// 80:89FB: docs/audio-port.md), and it carries the driver's status byte.

static uint8_t ApuRead(uint8_t port)
{
	if ((port & 3) == 3)
		return um_apu_status();
	return 0;
}

static void ApuWrite(uint8_t port, uint8_t v)
{
	port &= 3;
	um_io.apu_out[port] = v;
	um_io.apu_in[port] = v;
}

// --- the bus beyond bus.h's fast paths -----------------------------------------

uint8_t um_rd8_slow(uint32_t a)
{
	uint32_t bank = (a >> 16) & 0xFF;
	uint32_t off = a & 0xFFFF;

#ifdef UM_HOST
	++um_stat_rd_slow;
#endif
	if ((bank & 0x7F) < 0x40) {
		// $2000-$7FFF (below $2000 and $8000+ are bus.h's fast paths)
		return um_io_rd((uint16_t) off);
	}
	if (bank >= 0x70 && bank <= 0x7D && off < 0x8000)
		return um_sram[off & (UM_SRAM_SIZE - 1)];
	if (off >= 0x8000)
		return um_rom[(((bank & 0x7F) << 15) | (off - 0x8000)) & UM_ROM_MASK];
	return 0;
}

void um_wr8_slow(uint32_t a, uint8_t v)
{
	uint32_t bank = (a >> 16) & 0xFF;
	uint32_t off = a & 0xFFFF;

	if ((bank & 0x7F) < 0x40) {
		if (off >= 0x2000 && off < 0x8000)
			um_io_wr((uint16_t) off, v);
		return;
	}
	if (bank >= 0x70 && bank <= 0x7D && off < 0x8000)
		um_sram[off & (UM_SRAM_SIZE - 1)] = v;
}

// --- dispatch --------------------------------------------------------------

UM_RAMFN uint8_t um_io_rd(uint16_t addr)
{
	if (addr >= 0x2100 && addr <= 0x213F)
		return PpuRead((uint8_t) (addr - 0x2100));
	if (addr >= 0x2140 && addr <= 0x217F)
		return ApuRead((uint8_t) (addr - 0x2140));
	switch (addr) {
	case 0x4016:
	case 0x4017:
		return 0;
	case 0x4210: {
		uint8_t v = (uint8_t) (um_io.nmi_flag | 0x02);

		um_io.nmi_flag = 0;
		return v;
	}
	case 0x4211: {
		uint8_t v = um_io.irq_flag;

		um_io.irq_flag = 0;
		return v;
	}
	case 0x4212:
		return um_io.hvbjoy;
	case 0x4214: return (uint8_t) um_io.quot;
	case 0x4215: return (uint8_t) (um_io.quot >> 8);
	case 0x4216: return (uint8_t) um_io.prod_rem;
	case 0x4217: return (uint8_t) (um_io.prod_rem >> 8);
	case 0x4218: return (uint8_t) um_io.joy[0];
	case 0x4219: return (uint8_t) (um_io.joy[0] >> 8);
	case 0x421A: return (uint8_t) um_io.joy[1];
	case 0x421B: return (uint8_t) (um_io.joy[1] >> 8);
	default:
		break;
	}
	if (addr >= 0x4300 && addr < 0x4380)
		return um_io.dma[(addr >> 4) & 7][addr & 0xF];
	return 0;
}

static void IoWrite(uint16_t addr, uint8_t v);

UM_ONCHIP_FN void um_io_wr(uint16_t addr, uint8_t v)
{
	UM_PROF_IO(1);
	IoWrite(addr, v);
	UM_PROF_IO(0);
}

UM_RAMFN static void IoWrite(uint16_t addr, uint8_t v)
{
#ifdef UM_HOST
	{
		// The writes the translation could not resolve, by register
		// (host/main.c prints the commonest).
		extern unsigned long um_stat_io_by_addr[0x10000];

		++um_stat_io_wr;
		++um_stat_io_by_addr[addr];
	}
#endif
	if (addr >= 0x2100 && addr <= 0x213F) {
		PpuWrite((uint8_t) (addr - 0x2100), v);
		return;
	}
	if (addr >= 0x2140 && addr <= 0x217F) {
		ApuWrite((uint8_t) (addr - 0x2140), v);
		return;
	}
	if (addr >= 0x4300 && addr < 0x4380) {
		um_io.dma[(addr >> 4) & 7][addr & 0xF] = v;
		return;
	}
	switch (addr) {
	case 0x4200: um_io.nmitimen = v; break;
	case 0x4202: um_io.wrmpya = v; break;
	case 0x4203:
		um_io.prod_rem = (uint16_t) ((unsigned) um_io.wrmpya * v);
		break;
	case 0x4204: um_io.wrdiv = (uint16_t) ((um_io.wrdiv & 0xFF00) | v); break;
	case 0x4205: um_io.wrdiv = (uint16_t) ((um_io.wrdiv & 0x00FF) | ((unsigned) v << 8)); break;
	case 0x4206:
		if (v == 0) {
			um_io.quot = 0xFFFF;
			um_io.prod_rem = um_io.wrdiv;
		} else {
			um_io.quot = (uint16_t) (um_io.wrdiv / v);
			um_io.prod_rem = (uint16_t) (um_io.wrdiv % v);
		}
		break;
	case 0x4207: case 0x4208: case 0x4209: case 0x420A:
		um_io.htime_vtime[addr - 0x4207] = v;
		break;
	case 0x420B: DmaRun(v); break;
	case 0x420C: um_io.hdmaen = v; break;
	case 0x420D: um_io.memsel = v; break;
	default: break;
	}
}

void um_io_reset(void)
{
	memset(&um_ppu, 0, sizeof um_ppu);
	memset(&um_io, 0, sizeof um_io);
	// File statics: memset above does not reach them, and the host runs
	// several boots in one process.
	VmainSet(0);
	vram_page = ~0u;
	um_io.apu_in[0] = 0xAA;
	um_io.apu_in[1] = 0xBB;
}
