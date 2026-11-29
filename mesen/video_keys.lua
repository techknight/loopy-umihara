-- Umihara Kawase for the Casio Loopy
-- Copyright (C) 2026 Derek Quenneville
-- SPDX-License-Identifier: GPL-2.0-or-later
--
-- video_keys.lua: list the PPU/HDMA-related keys of emu.getState() during
-- attract-demo play (frame 2400), so the video_* scripts use the right
-- names. Verification tooling only (docs/methodology.md).
um.on_frame(function(f)
	if f == 2400 then
		local st = emu.getState()
		local keys = {}
		for k, v in pairs(st) do
			if type(k) == "string" and not k:find("^cpu") and not k:find("^spc")
				and not k:find("^dsp") and not k:find("layers%[") and not k:find("^sa1")
				and not k:find("^gsu") and not k:find("^cx4") then
				keys[#keys + 1] = k .. "=" .. tostring(v)
			end
		end
		table.sort(keys)
		for i = 1, #keys do um.out("video/state_keys.txt", keys[i]) end
		for _, k in ipairs({"ppu.layers[0].tilemapAddress", "ppu.layers[1].largeTiles"}) do
			um.out("video/state_keys.txt", k .. "=" .. tostring(st[k]))
		end
		um.stop(0)
	end
end)
