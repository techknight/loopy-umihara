// Shanghai: Triple Threat for the Casio Loopy
// Copyright (C) 2026 Derek Quenneville
// SPDX-License-Identifier: GPL-2.0-or-later
//
// Battery-backed save RAM. Blocks are tagged with a magic and a length so a
// fresh or foreign cart reads as empty, and the header is written last
// so a power cut mid-save leaves an absent block, not a torn one.
//
// SRAM is mapped at 0x02000000; the linker sizes it from SRAMSIZE.
//

#include "lp_save.h"

#define SRAM_BASE ((volatile uint8_t *) 0x02000000)

#define SAVE_MAGIC 0x53485454u /* "SHTT" */

struct block_header {
	uint32_t magic;
	uint16_t len;
};

int LP_SaveRead(uint32_t offset, void *dst, uint16_t len)
{
	struct block_header hdr;
	uint8_t *p = (uint8_t *) dst;
	uint16_t i;

	for (i = 0; i < sizeof hdr; ++i)
		((uint8_t *) &hdr)[i] = SRAM_BASE[offset + i];
	if (hdr.magic != SAVE_MAGIC || hdr.len != len)
		return 0;
	for (i = 0; i < len; ++i)
		p[i] = SRAM_BASE[offset + sizeof hdr + i];
	return 1;
}

void LP_SaveWrite(uint32_t offset, const void *src, uint16_t len)
{
	struct block_header hdr;
	const uint8_t *p = (const uint8_t *) src;
	uint16_t i;

	hdr.magic = SAVE_MAGIC;
	hdr.len = len;
	for (i = 0; i < len; ++i)
		SRAM_BASE[offset + sizeof hdr + i] = p[i];
	for (i = 0; i < sizeof hdr; ++i)
		SRAM_BASE[offset + i] = ((const uint8_t *) &hdr)[i];
}
