-- Umihara Kawase for the Casio Loopy
-- Copyright (C) 2026 Derek Quenneville
-- SPDX-License-Identifier: GPL-2.0-or-later
--
-- probe.lua: checks that Mesen's headless test runner works here.
-- Runs 300 frames, writes the frame count and a few WRAM bytes to
-- ../ref/mesen_probe.txt, saves a screenshot, and exits.
--
--   Mesen.exe --testrunner mesen\probe.lua "<rom>"

local OUT = "G:/LoopyUmihara/ref/"
local frames = 0

local function hex(addr, n)
	local t = {}
	for i = 0, n - 1 do
		t[#t + 1] = string.format("%02X", emu.read(addr + i, emu.memType.snesWorkRam))
	end
	return table.concat(t, " ")
end

emu.addEventCallback(function()
	frames = frames + 1
	if frames == 300 then
		local f = io.open(OUT .. "mesen_probe.txt", "w")
		f:write(string.format("frames %d\n", frames))
		f:write("0200: " .. hex(0x0200, 16) .. "\n")
		f:write("0240: " .. hex(0x0240, 16) .. "\n")
		f:write("1F00: " .. hex(0x1F00, 20) .. "\n")
		f:close()
		local png = emu.takeScreenshot()
		local s = io.open("G:/LoopyUmihara/screenshots/snes/mesen_probe_f300.png", "wb")
		s:write(png)
		s:close()
		emu.stop(0)
	end
end, emu.eventType.endFrame)
