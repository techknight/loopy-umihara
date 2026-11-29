-- Umihara Kawase for the Casio Loopy
-- Copyright (C) 2026 Derek Quenneville
-- SPDX-License-Identifier: GPL-2.0-or-later
--
-- reset_probe.lua: reset step 2 (docs/disasm.md "Reset"). Logs which side of the
-- signature test 80:8026-803F runs (80:8036 mismatch, 80:803C match) at power-on and
-- after a soft reset at frame RESET_AT, and the CPU state and the cells the two sides
-- could leave different when 80:8040 is reached and when 80:806F is reached.
-- Output: ref/<REF>/reset.txt

local OUT = "reset.txt"
local BUS = emu.memType.snesMemory
local RESET_AT = RESET_AT or 120
local boots = 0

local function cpu(tag)
	local s = emu.getState()
	um.out(OUT, string.format("boot %d %s: A=%04X X=%04X Y=%04X S=%04X P=%02X DB=%02X  1FFD-1FFF=%s  0208=%s  7E:AFFC=%s",
		boots, tag, s["cpu.a"], s["cpu.x"], s["cpu.y"], s["cpu.sp"], s["cpu.ps"], s["cpu.dbr"],
		um.hex(0x1FFD, 3), um.hex(0x208, 8), um.hex(0xAFFC, 8)))
end

emu.addMemoryCallback(function() boots = boots + 1; cpu("80:8026 before the test") end,
	emu.callbackType.exec, 0x808026, 0x808026, emu.cpuType.snes, BUS)
emu.addMemoryCallback(function() cpu("80:8036 mismatch side") end,
	emu.callbackType.exec, 0x808036, 0x808036, emu.cpuType.snes, BUS)
emu.addMemoryCallback(function() cpu("80:803C match side") end,
	emu.callbackType.exec, 0x80803C, 0x80803C, emu.cpuType.snes, BUS)
emu.addMemoryCallback(function() cpu("80:8040 after 82:C3BD") end,
	emu.callbackType.exec, 0x808040, 0x808040, emu.cpuType.snes, BUS)
emu.addMemoryCallback(function() cpu("80:806F after the clears") end,
	emu.callbackType.exec, 0x80806F, 0x80806F, emu.cpuType.snes, BUS)

um.on_frame(function(f)
	if f == RESET_AT then
		um.out(OUT, string.format("frame %d: soft reset", f))
		emu.reset()
	end
	if f >= RESET_AT + 60 then um.stop(0) end
end)
