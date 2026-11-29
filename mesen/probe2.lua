-- Umihara Kawase for the Casio Loopy
-- Copyright (C) 2026 Derek Quenneville
-- SPDX-License-Identifier: GPL-2.0-or-later
--
-- probe2.lua: minimal test-runner check without file I/O.
-- Exit code 42 at frame 300 proves the script ran; stdout carries
-- the WRAM bytes if print() reaches it.
local frames = 0
print("probe2 loaded")
emu.addEventCallback(function()
	frames = frames + 1
	if frames == 300 then
		local t = {}
		for i = 0, 15 do
			t[#t + 1] = string.format("%02X", emu.read(0x0200 + i, emu.memType.snesWorkRam))
		end
		print("f300 0200: " .. table.concat(t, " "))
		print("io=" .. tostring(io) .. " os=" .. tostring(os))
		emu.stop(42)
	end
end, emu.eventType.endFrame)
