// Umihara Kawase for the Casio Loopy
// SPDX-License-Identifier: GPL-2.0-or-later
//
// SNES I/O for the translated game code: the PPU's memory ports and
// registers (kept as state for the renderer), DMA, the arithmetic registers,
// joypad, and the APU ports. Behaviour is the hardware's as documented for
// SNES emulation; where the game's use of a register is still unread, the
// model is the plain one and the trace comparison against the original
// (docs/port-design.md) is what shows it is enough.

#include <string.h>

#include "snes/bus.h"
#include "snes/io.h"

um_ppu_t um_ppu;
um_io_t um_io;

// --- PPU -------------------------------------------------------------------

static void VramWrite(uint8_t v, int high)
{
	uint16_t addr = (uint16_t) (um_ppu.vram_addr & 0x7FFF);
	uint8_t mode = um_ppu.reg[0x15];
	static const uint16_t steps[4] = { 1, 32, 128, 128 };

	um_ppu.vram[(uint32_t) addr * 2u + (unsigned) high] = v;
	// $2115 bit 7: increment after the high byte ($2119) instead of the low.
	if (((mode & 0x80) != 0) == (high != 0))
		um_ppu.vram_addr = (uint16_t) (um_ppu.vram_addr + steps[mode & 3]);
	++um_ppu.vram_writes;
}

static void PpuWrite(uint8_t r, uint8_t v)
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
		break;
	}
}

static uint8_t PpuRead(uint8_t r)
{
	int32_t mul;

	switch (r) {
	case 0x34: case 0x35: case 0x36:
		mul = (int32_t) um_ppu.m7a * (int32_t) um_ppu.m7b;
		return (uint8_t) (mul >> ((r - 0x34) * 8));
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

static void DmaRun(uint8_t channels)
{
	static const uint8_t mode_len[8] = { 1, 2, 2, 4, 4, 4, 2, 4 };
	static const uint8_t mode_ofs[8][4] = {
		{ 0, 0, 0, 0 }, { 0, 1, 0, 1 }, { 0, 0, 0, 0 }, { 0, 0, 1, 1 },
		{ 0, 1, 2, 3 }, { 0, 1, 0, 1 }, { 0, 0, 0, 0 }, { 0, 0, 1, 1 },
	};
	unsigned ch;

	for (ch = 0; ch < 8; ++ch) {
		uint8_t *c = um_io.dma[ch];
		uint8_t ctrl;
		uint32_t src;
		uint32_t count;
		uint8_t bbus;
		unsigned k = 0;

		if (!(channels & (1u << ch)))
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
// The IPL ROM's upload handshake is modelled so the game's upload loop
// (9D:8008) runs as on the console; after the driver starts, each port
// reads back what the game last wrote to it. Replaced by the audio
// backend's model once docs/audio.md settles the driver's replies.

static uint8_t ApuRead(uint8_t port)
{
	return um_io.apu_in[port & 3];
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

uint8_t um_io_rd(uint16_t addr)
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

void um_io_wr(uint16_t addr, uint8_t v)
{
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
	um_io.apu_in[0] = 0xAA;
	um_io.apu_in[1] = 0xBB;
}
