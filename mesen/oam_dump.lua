-- Umihara Kawase for the Casio Loopy
-- Copyright (C) 2026 Derek Quenneville
-- SPDX-License-Identifier: GPL-2.0-or-later
--
-- oam_dump.lua: the original's visible sprites at hook frames (counted at
-- 80:80EA as the port counts them), in the format of `umhost oam`, plus
-- Mesen's OAM address and priority state. Work RAM zeroed at reset.
--   --define FRAMES="2099,2100" --define STOP_FRAME=2101
-- Output: ref/oam_dump.txt

local list = {}
for n in string.gmatch(FRAMES or "", "%d+") do list[tonumber(n)] = true end
local MAXF = STOP_FRAME or 2101
local frame = 0
local OAM = emu.memType.snesSpriteRam

local zeroed = false
emu.addMemoryCallback(function()
	if zeroed then return end
	zeroed = true
	for i = 0, 0x1FFFF do emu.write(i, 0, emu.memType.snesWorkRam) end
end, emu.callbackType.exec, 0x808000, 0x808000, emu.cpuType.snes, emu.memType.snesMemory)

emu.addMemoryCallback(function()
	frame = frame + 1
	if list[frame] then
		local s = emu.getState()
		um.out("oam_dump.txt", string.format("frame %d oamBase %s prio %s", frame,
			tostring(s["ppu.oamBaseAddress"]), tostring(s["ppu.enableOamPriority"])))
		for n = 0, 127 do
			local x = emu.read(n * 4, OAM)
			local y = emu.read(n * 4 + 1, OAM)
			local tile = emu.read(n * 4 + 2, OAM)
			local attr = emu.read(n * 4 + 3, OAM)
			local hib = (emu.read(0x200 + (n >> 2), OAM) >> ((n & 3) * 2)) & 3
			if not (y >= 0xE0 and y < 0xF0) then
				um.out("oam_dump.txt", string.format("  %3d x %3d y %3d tile %02X attr %02X hi %d",
					n, x | ((hib & 1) << 8), y, tile, attr, hib))
			end
		end
	end
	if frame >= MAXF then um.stop(0) end
end, emu.callbackType.exec, 0x8080EA, 0x8080EA, emu.cpuType.snes, emu.memType.snesMemory)
