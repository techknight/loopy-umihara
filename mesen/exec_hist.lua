-- Umihara Kawase for the Casio Loopy
-- Copyright (C) 2026 Derek Quenneville
-- SPDX-License-Identifier: GPL-2.0-or-later
--
-- exec_hist.lua: how often each 65816 instruction runs in a range of
-- frames, on the original. Input for choosing what the translator's code
-- generation should make cheapest (docs/port-design.md "Speed on the
-- Loopy"); it decides no behaviour.
--   --define FROM=2100 --define TO=2900   frames (um.on_frame count)
-- The kernel's idle waits (80:80ED-80F0, 80:80F4-80F7) are left out, as in
-- mesen/exec_census.lua.
-- Output: ref/exec_hist.txt ("addr count", bank-normalised, by address)

local FROM = FROM or 2100
local TO = TO or 2900
local counts = {}
local on = false

local function hit(addr)
	if not on then return end
	local a = addr & 0x7FFFFF
	if (a >= 0x0080ED and a <= 0x0080F0) or (a >= 0x0080F4 and a <= 0x0080F7) then
		return
	end
	counts[a] = (counts[a] or 0) + 1
end

emu.addMemoryCallback(function(addr) hit(addr) end, emu.callbackType.exec,
	0x008000, 0x3FFFFF, emu.cpuType.snes, emu.memType.snesMemory)
emu.addMemoryCallback(function(addr) hit(addr) end, emu.callbackType.exec,
	0x808000, 0xBFFFFF, emu.cpuType.snes, emu.memType.snesMemory)

um.on_frame(function(f)
	if f == FROM then on = true end
	if f >= TO then
		local addrs = {}
		for a in pairs(counts) do addrs[#addrs + 1] = a end
		table.sort(addrs)
		um.out("exec_hist.txt", string.format("# frames %d-%d, distinct %d", FROM, TO, #addrs))
		for _, a in ipairs(addrs) do
			um.out("exec_hist.txt", string.format("%06X %d", a, counts[a]))
		end
		um.stop(0)
	end
end)
