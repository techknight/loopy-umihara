-- Umihara Kawase for the Casio Loopy
-- Copyright (C) 2026 Derek Quenneville
-- SPDX-License-Identifier: GPL-2.0-or-later
--
-- sram_dump.lua: the original's battery RAM ($70:0000-07FF, 2 KB) at a
-- frame, as hex lines like wram_trace.lua's dumps. The reference for the
-- port's save RAM (Loopy save RAM offset 0x1800, src/snes/bus.h): with a
-- fresh cartridge the attract demo selection at the title's timeout finds
-- it invalid (82:C1E5) and the game formats it (82:C310, docs/disasm.md).
--   --define AT=2100      frame (um.on_frame count) to dump at
-- Mesen starts with save RAM of zeros when no .srm is present; the runner
-- passes no save file.
-- Output: ref/sram_f<AT>.hex

local AT = AT or 2100
local S = emu.memType.snesSaveRam

um.on_frame(function(f)
	if f ~= AT then return end
	local t = {}
	for i = 0, 0x7FF do
		t[#t + 1] = string.format("%02X", emu.read(i, S))
		if #t == 32 then
			um.out(string.format("sram_f%d.hex", AT), string.format("%05X ", i - 31) .. table.concat(t))
			t = {}
		end
	end
	um.stop(0)
end)
