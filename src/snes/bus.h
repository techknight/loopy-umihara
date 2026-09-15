// Umihara Kawase for the Casio Loopy
// SPDX-License-Identifier: GPL-2.0-or-later
//
// The SNES address space as this cartridge sees it (LoROM, FastROM, 2 KB
// battery RAM at $70-$7D:0000). Work RAM is a plain array so traces of the
// port and of the original compare by address (docs/port-design.md).

#ifndef UM_SNES_BUS_H
#define UM_SNES_BUS_H

#include <stdint.h>

#define UM_WRAM_SIZE 0x20000u
#define UM_SRAM_SIZE 0x800u

extern uint8_t um_wram[UM_WRAM_SIZE];
extern uint8_t um_sram[UM_SRAM_SIZE];
extern const uint8_t *um_rom;   // 1 MB, unheadered
extern uint32_t um_rom_size;

uint8_t um_io_rd(uint16_t addr);
void um_io_wr(uint16_t addr, uint8_t v);

static inline uint8_t um_rd8(uint32_t a)
{
	uint32_t bank = (a >> 16) & 0xFF;
	uint32_t off = a & 0xFFFF;

	if (bank == 0x7E || bank == 0x7F)
		return um_wram[((bank - 0x7E) << 16) | off];
	if ((bank & 0x7F) < 0x40) {
		if (off < 0x2000)
			return um_wram[off];
		if (off >= 0x8000)
			return um_rom[(((bank & 0x7F) << 15) | (off - 0x8000)) % um_rom_size];
		return um_io_rd((uint16_t) off);
	}
	if (bank >= 0x70 && bank <= 0x7D && off < 0x8000)
		return um_sram[off & (UM_SRAM_SIZE - 1)];
	if (off >= 0x8000)
		return um_rom[(((bank & 0x7F) << 15) | (off - 0x8000)) % um_rom_size];
	return 0;
}

static inline void um_wr8(uint32_t a, uint8_t v)
{
	uint32_t bank = (a >> 16) & 0xFF;
	uint32_t off = a & 0xFFFF;

	if (bank == 0x7E || bank == 0x7F) {
		um_wram[((bank - 0x7E) << 16) | off] = v;
		return;
	}
	if ((bank & 0x7F) < 0x40) {
		if (off < 0x2000)
			um_wram[off] = v;
		else if (off < 0x8000)
			um_io_wr((uint16_t) off, v);
		return;
	}
	if (bank >= 0x70 && bank <= 0x7D && off < 0x8000)
		um_sram[off & (UM_SRAM_SIZE - 1)] = v;
}

static inline uint16_t um_rd16(uint32_t a)
{
	uint16_t lo = um_rd8(a);

	return (uint16_t) (lo | (um_rd8((a + 1) & 0xFFFFFF) << 8));
}

static inline void um_wr16(uint32_t a, uint16_t v)
{
	um_wr8(a, (uint8_t) v);
	um_wr8((a + 1) & 0xFFFFFF, (uint8_t) (v >> 8));
}

// Direct page and stack addresses: bank 0, wrapping at 16 bits.
static inline uint16_t um_rd16z(uint16_t a)
{
	uint16_t lo = um_rd8(a);

	return (uint16_t) (lo | (um_rd8((uint16_t) (a + 1)) << 8));
}

static inline void um_wr16z(uint16_t a, uint16_t v)
{
	um_wr8(a, (uint8_t) v);
	um_wr8((uint16_t) (a + 1), (uint8_t) (v >> 8));
}

static inline uint32_t um_rd24z(uint16_t a)
{
	return (uint32_t) um_rd16z(a) | ((uint32_t) um_rd8((uint16_t) (a + 2)) << 16);
}

#endif
