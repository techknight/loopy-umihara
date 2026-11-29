-- Umihara Kawase for the Casio Loopy
-- Copyright (C) 2026 Derek Quenneville
-- SPDX-License-Identifier: GPL-2.0-or-later
--
-- pause_menu_probe.lua: the replay menu opened from the pause (80:EB77-EBAA ->
-- 82:AB25) during a game, to see the labels drawn with whatever VRAM words
-- $0010-$02FF hold during field play (the menu loads no font). START at the title,
-- then once the field loop has run PASSES passes: Start (pause), release, Select.
-- Pad forced at 80:8134. Output: ref/<REF>/pause_menu.txt, pause_menu_vram.txt
-- (VRAM words $0000-$02FF, the BG3 font area, 90 frames into the menu),
-- shots pause_menu/*.png

local W = emu.memType.snesWorkRam
local BUS = emu.memType.snesMemory
local OUT = "pause_menu.txt"
local PASSES = PASSES or 120

local passes = 0
local p0 = nil
local menu = nil
emu.addMemoryCallback(function() passes = passes + 1; if passes == PASSES then p0 = um.frame end end,
	emu.callbackType.exec, 0x80877B, 0x80877B, emu.cpuType.snes, BUS)
emu.addMemoryCallback(function()
	if not menu then menu = um.frame end
	um.out(OUT, string.format("%d menu set-up (82:AC1B), field %02X, passes %d", um.frame + 1, um.r8(0x25B), passes))
end, emu.callbackType.exec, 0x82AC1B, 0x82AC1B, emu.cpuType.snes, BUS)
emu.addMemoryCallback(function()
	um.out(OUT, string.format("%d 82:AB25 entered", um.frame + 1))
end, emu.callbackType.exec, 0x82AB25, 0x82AB25, emu.cpuType.snes, BUS)

emu.addMemoryCallback(function()
	local f = um.frame + 1
	local v = 0
	if f >= 420 and f < 426 then v = 0x1000 end         -- START at the title
	if p0 then
		local d = f - p0
		if d >= 0 and d < 4 then v = 0x1000 end          -- Start: pause
		if d >= 30 and d < 34 then v = 0x2000 end        -- Select: replay menu
	end
	emu.write(0x240, v & 0xFF, W)
	emu.write(0x241, v >> 8, W)
	emu.write(0x242, 0, W)
	emu.write(0x243, 0, W)
end, emu.callbackType.exec, 0x808134, 0x808134, emu.cpuType.snes, BUS)

um.on_frame(function(f)
	if p0 and f == p0 + 20 then um.shot(string.format("pause_menu/paused_%05d.png", f)) end
	if menu and f == menu + 90 then
		um.shot(string.format("pause_menu/menu_%05d.png", f))
		local V = emu.memType.snesVideoRam
		for base = 0, 0x5FF, 0x20 do
			local t = {}
			for i = 0, 0x1F do t[#t + 1] = string.format("%02X", emu.read(base + i, V)) end
			um.out("pause_menu_vram.txt", string.format("%04X %s", base // 2, table.concat(t)))
		end
	end
	if menu and f > menu + 100 then um.stop(0) end
	if f > 9000 then um.out(OUT, "timeout"); um.stop(1) end
end)
