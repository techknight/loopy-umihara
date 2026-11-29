-- Umihara Kawase for the Casio Loopy
-- Copyright (C) 2026 Derek Quenneville
-- SPDX-License-Identifier: GPL-2.0-or-later
--
-- cgram_writer_probe.lua: find where to look for runtime colour cycling.
-- Forces field FIELD (default $00) at 80:88BB like comp_probe.lua and logs
-- the CPU address of the first writes to the CGRAM shadow colour COLOUR
-- (default $71 -> $7E:5200 + 2*$71) after the field set-up 80:8757.
-- Verification/lookup only. Output: ref/gfx/cgram_writer.txt
local F = FIELD or 0
local C = COLOUR or 0x71
local addr = 0x7E5200 + 2 * C
local loaded = false
local hits = 0
emu.addMemoryCallback(function() emu.write(0x025B, F, emu.memType.snesWorkRam) end,
	emu.callbackType.exec, 0x8088BB)
emu.addMemoryCallback(function() loaded = true end, emu.callbackType.exec, 0x808757)
emu.addMemoryCallback(function(a, v)
	if not loaded then return end
	hits = hits + 1
	if hits <= 6 then
		local s = emu.getState()
		um.out("gfx/cgram_writer.txt", string.format("frame %d write %06X = %02X pc %02X:%04X",
			um.frame, a, v, s["cpu.k"], s["cpu.pc"]))
	end
	if hits >= 6 then um.stop(0) end
end, emu.callbackType.write, addr, addr)
um.on_frame(function(f) if f > 4000 then um.out("gfx/cgram_writer.txt", "hits " .. hits) um.stop(1) end end)
