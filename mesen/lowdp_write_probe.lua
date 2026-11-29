-- Umihara Kawase for the Casio Loopy
-- Copyright (C) 2026 Derek Quenneville
-- SPDX-License-Identifier: GPL-2.0-or-later
--
-- lowdp_write_probe.lua: write watch over WRAM $0000-$007F during field
-- play and what 82:924E reads there, cited by docs/physics.md §4 "Phase
-- plates" (82:924E). Verification only.
--   python tools/mesen_run.py mesen/lowdp_write_probe.lua --ref <ref>/re-physics2
-- The attract demo's field is replaced at 80:88BB by each field of LIST in
-- turn (as mesen/comp_probe.lua does); from 80:8757 (end of set-up) on, every
-- write to $0000-$007F is logged once per (address, PC) with a count, and
-- every pass through 82:924E logs X and the word at $0000+X.
-- Output: lowdp/writes.txt, lowdp/r924e.txt
local W = emu.memType.snesWorkRam
local LIST = { 0x0F, 0x25, 0x26, 0x3A, 0x08, 0x07 }
local idx = 1
local cur = LIST[idx]
local loaded = nil
local armed = 0
local seen = {}
local order = {}
local function note(a, v)
	if not loaded then return end
	local s = emu.getState()
	local key = string.format("%02X %04X %02X:%04X", cur, a & 0xFFFF, s["cpu.k"], s["cpu.pc"])
	local e = seen[key]
	if not e then
		e = { n = 0, first = um.frame - loaded }
		seen[key] = e
		order[#order + 1] = key
	end
	e.n = e.n + 1
end
emu.addMemoryCallback(note, emu.callbackType.write, 0x0000, 0x007F, emu.cpuType.snes, W)

emu.addMemoryCallback(function()
	emu.write(0x025B, cur, W)
	armed = um.frame
end, emu.callbackType.exec, 0x8088BB)

emu.addMemoryCallback(function()
	loaded = um.frame
	um.out("lowdp/r924e.txt", string.format("# field %02X loaded frame %d", cur, um.frame))
end, emu.callbackType.exec, 0x808757)

local nread = 0
emu.addMemoryCallback(function()
	local s = emu.getState()
	local x = s["cpu.x"]
	nread = nread + 1
	if nread <= 400 then
		um.out("lowdp/r924e.txt", string.format("%02X d=%d X=%04X word=%04X", cur, um.frame - (loaded or 0),
			x, um.r16(x & 0xFFFF)))
	end
end, emu.callbackType.exec, 0x82924E, 0x82924E)

local function dump()
	for _, k in ipairs(order) do
		um.out("lowdp/writes.txt", string.format("%s n=%d first=%d", k, seen[k].n, seen[k].first))
	end
	seen = {}
	order = {}
end

local function next_field()
	dump()
	idx = idx + 1
	if idx > #LIST then um.stop(0) return end
	cur = LIST[idx]
	loaded = nil
	armed = 0
	nread = 0
	emu.reset()
end

um.on_frame(function(f)
	if loaded then
		if f - loaded >= (FRAMES or 1000) then next_field() return end
	elseif armed > 0 and f - armed > 900 then
		um.out("lowdp/writes.txt", string.format("# field %02X: no load", cur))
		next_field()
	end
	if f > 25000 then dump(); um.stop(2) end
end)
