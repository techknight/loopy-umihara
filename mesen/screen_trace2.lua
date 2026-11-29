-- Umihara Kawase for the Casio Loopy
-- Copyright (C) 2026 Derek Quenneville
-- SPDX-License-Identifier: GPL-2.0-or-later
--
-- screen_trace2.lua: screenshots of the original named by the PPU state
-- they were drawn from, for tools/screencmp.py against `umhost shots`.
--
-- The game's frames are counted at the kernel's wait for the next NMI
-- (80:80EA), as the port counts them. A picture is drawn between Mesen's
-- startFrame and endFrame events; if h frames had been counted when it
-- started, the last NMI before it followed frame h, so it shows the state
-- the port has at its frame h+1 hook (plus the few register writes the
-- tasks make before that hook). The screenshot is taken at endFrame and
-- saved as f<h+1>. Taking it inside the game code instead gave a picture
-- one or two frames old depending on how long the frame's work ran.
-- Work RAM is zeroed at reset as in mesen/wram_trace.lua.
--   --define SHOTS="2000,2100" --define STOP_FRAME=2101 [--define TAG=name]
-- Output: screenshots/snes/<TAG>/fNNNNN.png

local list = {}
for n in string.gmatch(SHOTS or "", "%d+") do list[tonumber(n)] = true end
local tag = TAG or "screens2"
local MAXF = STOP_FRAME or 1000
local hooks = 0
local at_start = -1
local taken = {}

local zeroed = false
emu.addMemoryCallback(function()
	if zeroed then return end
	zeroed = true
	for i = 0, 0x1FFFF do emu.write(i, 0, emu.memType.snesWorkRam) end
end, emu.callbackType.exec, 0x808000, 0x808000, emu.cpuType.snes, emu.memType.snesMemory)

emu.addMemoryCallback(function()
	hooks = hooks + 1
end, emu.callbackType.exec, 0x8080EA, 0x8080EA, emu.cpuType.snes, emu.memType.snesMemory)

emu.addEventCallback(function()
	at_start = hooks
end, emu.eventType.startFrame)

emu.addEventCallback(function()
	local f = at_start + 1
	if list[f] and not taken[f] then
		taken[f] = true
		um.shot(string.format("snes/%s/f%05d.png", tag, f))
	end
	if hooks >= MAXF then um.stop(0) end
end, emu.eventType.endFrame)
