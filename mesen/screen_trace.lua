-- Umihara Kawase for the Casio Loopy
-- Copyright (C) 2026 Derek Quenneville
-- SPDX-License-Identifier: GPL-2.0-or-later
--
-- screen_trace.lua: screenshots of the original at frames counted the way
-- the port counts them (once per pass through the kernel's wait for the
-- next NMI, 80:80EA), for tools/screencmp.py against `umhost shots`.
-- Work RAM is zeroed at reset as in mesen/wram_trace.lua.
--   --define SHOTS="100,400,1000" --define STOP_FRAME=1001 [--define TAG=name]
-- Output: screenshots/snes/<TAG>/fNNNNN.png

local list = {}
for n in string.gmatch(SHOTS or "", "%d+") do list[tonumber(n)] = true end
local tag = TAG or "screens"
local MAXF = STOP_FRAME or 1000
local frame = 0

local zeroed = false
emu.addMemoryCallback(function()
	if zeroed then return end
	zeroed = true
	for i = 0, 0x1FFFF do emu.write(i, 0, emu.memType.snesWorkRam) end
end, emu.callbackType.exec, 0x808000, 0x808000, emu.cpuType.snes, emu.memType.snesMemory)

emu.addMemoryCallback(function()
	frame = frame + 1
	if list[frame] then
		um.shot(string.format("snes/%s/f%05d.png", tag, frame))
	end
	if frame >= MAXF then um.stop(0) end
end, emu.callbackType.exec, 0x8080EA, 0x8080EA, emu.cpuType.snes, emu.memType.snesMemory)
