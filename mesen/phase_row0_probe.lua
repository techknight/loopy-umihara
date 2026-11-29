-- Umihara Kawase for the Casio Loopy
-- Copyright (C) 2026 Derek Quenneville
-- SPDX-License-Identifier: GPL-2.0-or-later
--
-- phase_row0_probe.lua: check cited by docs/physics.md §4 "Phase plates"
-- (82:924E clears the kind bits of map row 0). Field $26 (or --define
-- FIELD=n) forced at 80:88BB; map row 0 cells ($7E:4100-4127) and the
-- border row -1 ($7E:40C0-40E7) at 80:8757 and at the first passes through
-- 82:924E (before and after the call). Verification only.
--   python tools/mesen_run.py mesen/phase_row0_probe.lua --ref <ref>/re-physics2
local W = emu.memType.snesWorkRam
local loaded = nil
local function row(a, n)
	local t = {}
	for i = 0, n - 1 do t[#t + 1] = string.format("%02X", emu.read(a + i, W)) end
	return table.concat(t, " ")
end
emu.addMemoryCallback(function() emu.write(0x025B, FIELD or 0x26, W) end, emu.callbackType.exec, 0x8088BB)
emu.addMemoryCallback(function()
	loaded = um.frame
	um.out("row0/row0.txt", "load 4100: " .. row(0x4100, 40))
	um.out("row0/row0.txt", "load 40C0: " .. row(0x40C0, 40))
end, emu.callbackType.exec, 0x808757)
local n = 0
emu.addMemoryCallback(function()
	n = n + 1
	if n <= 3 then
		local x = emu.getState()["cpu.x"]
		um.out("row0/row0.txt", string.format("924E #%d d=%d X=%04X word=%04X 4100: %s", n, um.frame - (loaded or 0), x,
			um.r16(x & 0xFFFF), row(0x4100, 40)))
	end
end, emu.callbackType.exec, 0x82924E, 0x82924E)
emu.addMemoryCallback(function()
	if n <= 3 then um.out("row0/row0.txt", "after 9262 4100: " .. row(0x4100, 40)) end
end, emu.callbackType.exec, 0x829262, 0x829262)
um.on_frame(function(f)
	if loaded and f - loaded >= 60 then
		um.out("row0/row0.txt", "d=60 4100: " .. row(0x4100, 40))
		um.stop(0)
	end
	if f > 6000 then um.stop(2) end
end)
