-- Umihara Kawase for the Casio Loopy
-- Copyright (C) 2026 Derek Quenneville
-- SPDX-License-Identifier: GPL-2.0-or-later
--
-- state_keys.lua: print the keys emu.getState() offers (CPU registers and
-- flags) at frame 400, so scripts use the right names.
um.on_frame(function(f)
	if f == 400 then
		local st = emu.getState()
		local keys = {}
		for k, v in pairs(st) do
			if type(k) == "string" and (k:find("cpu") or k:find("snes")) then
				keys[#keys + 1] = k .. "=" .. tostring(v)
			end
		end
		table.sort(keys)
		for i = 1, math.min(#keys, 80) do print(keys[i]) end
		um.stop(0)
	end
end)
