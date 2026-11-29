-- Umihara Kawase for the Casio Loopy
-- Copyright (C) 2026 Derek Quenneville
-- SPDX-License-Identifier: GPL-2.0-or-later
--
-- menu_probe.lua (docs/gfx.md "Menu band"): the replay menu 82:AB1E from the
-- title (Down at 420, Start at 440, as test/input/title_replay.txt), pad
-- forced at 80:8134. Logs the HDMA table chosen at 82:AC1B (A = table,
-- Y = BG3 V scroll) and takes screenshots.

local W = emu.memType.snesWorkRam
local BUS = emu.memType.snesMemory
local OUT = "menu.txt"

emu.addMemoryCallback(function()
	local f = um.frame + 1
	local v = 0
	if f >= 420 and f < 426 then v = 0x0400 end
	if f >= 440 and f < 446 then v = 0x1000 end
	emu.write(0x240, v & 0xFF, W)
	emu.write(0x241, v >> 8, W)
	emu.write(0x242, 0, W)
	emu.write(0x243, 0, W)
end, emu.callbackType.exec, 0x808134, 0x808134, emu.cpuType.snes, BUS)

local at = nil
emu.addMemoryCallback(function()
	local s = emu.getState()
	um.out(OUT, string.format("%d AC1B table=%04X bg3v=%04X 0204=%04X", um.frame + 1, s["cpu.a"], s["cpu.y"],
		emu.read(0x204, W) | (emu.read(0x205, W) << 8)))
	at = um.frame
end, emu.callbackType.exec, 0x82AC1B, 0x82AC1B, emu.cpuType.snes, BUS)

um.on_frame(function(f)
	if at and (f == at + 60 or f == at + 120) then
		um.shot(string.format("menu/m%05d.png", f))
	end
	if at and f > at + 130 then um.stop(0) end
	if f > 3000 then um.stop(1) end
end)
