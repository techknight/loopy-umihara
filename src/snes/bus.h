// Umihara Kawase for the Casio Loopy
// Copyright (C) 2026 Derek Quenneville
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
// The image is exactly 1 MB (tools/sfc.py), so ROM mirroring is a mask; a
// `%` here was a library division on every ROM read on the SH-1.
#define UM_ROM_MASK 0xFFFFFu

extern uint8_t um_wram[UM_WRAM_SIZE];
#ifdef CASIO_LOOPY
// The game's battery RAM is the Loopy cartridge's own: the SNES 2 KB at
// offset 0x1800 of the 8 KB save RAM (0x02000000), so the game keeps and
// checks its records itself, as on the SNES cartridge. The lower part holds
// PROFILE=1 builds' dumps (platform/lp_main.c, platform/lp_profblock.c).
#define um_sram ((uint8_t *) 0x02001800ul)
#else
extern uint8_t um_sram[UM_SRAM_SIZE];
#endif
extern const uint8_t *um_rom;   // 1 MB, unheadered
extern uint32_t um_rom_size;
// For banks with bit 6 clear ($00-$3F, $80-$BF): the start of that bank's
// $8000-$FFFF in the ROM image, so a read there is um_rombank[bank &
// $3F][addr - $8000] (a bank and its mirror $80 above are the same LoROM
// bank). Set by um_reset; on-chip on the cartridge (run.c).
extern const uint8_t *um_rombank[64];

uint8_t um_io_rd(uint16_t addr);
void um_io_wr(uint16_t addr, uint8_t v);
// A write to PPU register $2100 + r (translated code, address known).
void um_ppu_wr(uint8_t r, uint8_t v);
// A write to VRAM data $2118 (high = 0) or $2119 (high = 1).
void um_vram_wr(uint8_t v, int high);

// The common cases first, each one mask and compare: the low-RAM mirror
// (banks $00-$3F/$80-$BF, $0000-$1FFF), ROM in those banks ($8000-$FFFF),
// then $7E/$7F. The order changes nothing about which address maps where.
// The run-time helpers the translated code calls most (chunk calls, I/O,
// the APU tick) run from work RAM on the cartridge, as the hottest chunks
// do (UM_HOT, xlat.h): the startup code copies .ramfunc there with .data.
#ifdef CASIO_LOOPY
#define UM_RAMFN __attribute__((section(".ramfunc")))
#else
#define UM_RAMFN
#endif
// Small state touched at every chunk entry and exit lives in the CPU's
// on-chip RAM on the cartridge (tools/loopy.ld .onchip): one cycle an
// access, and work RAM's open row is left to the code and its data.
// Initialised data only (the section is copied up at boot, not cleared).
// UM_ONCHIP_FN puts the tiniest hottest functions there too: a fetch from
// on-chip RAM is one cycle and leaves work RAM's row alone. (Code and data
// take separate names: GCC refuses both in one section.)
#ifdef CASIO_LOOPY
#define UM_ONCHIP __attribute__((section(".onchip.data")))
#define UM_ONCHIP_FN __attribute__((section(".onchip.text")))
#else
#define UM_ONCHIP
#define UM_ONCHIP_FN
#endif

uint8_t um_rd8_slow(uint32_t a);
void um_wr8_slow(uint32_t a, uint8_t v);

static inline uint8_t um_rd8(uint32_t a)
{
	if ((a & 0x40E000u) == 0)
		return um_wram[a & 0x1FFFu];
	if ((a & 0x408000u) == 0x008000u)
		return um_rom[((((a >> 16) & 0x3Fu) << 15) | (a & 0x7FFFu)) & UM_ROM_MASK];
	if (((a >> 17) & 0x7Fu) == 0x3Fu)
		return um_wram[a & 0x1FFFFu];
	return um_rd8_slow(a);
}

static inline void um_wr8(uint32_t a, uint8_t v)
{
	if ((a & 0x40E000u) == 0) {
		um_wram[a & 0x1FFFu] = v;
		return;
	}
	if (((a >> 17) & 0x7Fu) == 0x3Fu) {
		um_wram[a & 0x1FFFFu] = v;
		return;
	}
	um_wr8_slow(a, v);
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
