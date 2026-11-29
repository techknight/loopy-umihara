-- Umihara Kawase for the Casio Loopy
-- Copyright (C) 2026 Derek Quenneville
-- SPDX-License-Identifier: GPL-2.0-or-later
--
-- collision_fuzz_probe.lua (docs/physics.md §4 "Collision verification",
-- randomised calls; replay with tools/physcheck/collision_verify.py <ref>
-- fuzz_8b82.txt):
--   python tools/mesen_run.py mesen/collision_fuzz_probe.lua --ref <ref>/re-physics/collision
-- Differential test of 81:8B82 on the original. From frame
-- START on, each call of 81:8B82 (whoever the caller) is taken over: its
-- inputs $A2-$AA are replaced by random ones and the map cells around the
-- body by a random pattern; at 81:8FF6 the outputs are logged, the map
-- cells and $A2-$AA are put back and $CA is set to $8000, so the caller
-- sees "on the floor, did not move". The logged window lets the Python
-- transcription (tools/physcheck/collision_model.py) replay the same call.
-- Verification only.
--
--   --define START=2600 --define NTEST=4000 --define SEED=1
-- Output: <ref>/fuzz_8b82.txt (same format as coll_8b82.txt)

local START = START or 2600
local NTEST = NTEST or 4000
local W = emu.memType.snesWorkRam
local BUS = emu.memType.snesMemory
local CPU = emu.cpuType.snes
math.randomseed(SEED or 1)

local function w16(a) return emu.read(a, W) | (emu.read(a + 1, W) << 8) end
local function s16(a, v)
	emu.write(a, v & 0xFF, W); emu.write(a + 1, (v >> 8) & 0xFF, W)
end
local function on(addr, fn)
	emu.addMemoryCallback(fn, emu.callbackType.exec, addr, addr, CPU, BUS)
end

local function rnd(lo, hi) return math.random(lo, hi) end

local function cellbyte(density)
	local r = math.random()
	if r < density then
		return (rnd(1, 23) << 3) | rnd(0, 7)
	elseif r < density + 0.03 then
		return rnd(1, 7)             -- marker byte, shape 0
	end
	return 0
end

local ntest = 0
local saved = nil
local pend = nil
local passes = 0

on(0x818B82, function()
	if um.frame < START or ntest >= NTEST then return end
	local mode = rnd(1, 10)
	local a2 = rnd(0, 3) * 0x40
	local a8 = rnd(-0x180, 0x180) & 0xFFFF
	local aa = rnd(-0x180, 0x180) & 0xFFFF
	local px, py
	if mode == 1 then
		px = rnd(0, 24)                      -- left edge
		a8 = rnd(-0x180, 0x40) & 0xFFFF
	elseif mode == 2 then
		px = rnd(480, 506)                   -- right edge
		a8 = rnd(-0x40, 0x180) & 0xFFFF
	else
		px = rnd(24, 480)
	end
	py = rnd(64, 440)
	local a4 = ((px << 6) | rnd(0, 63)) & 0xFFFF
	local a6 = (((py + 0x100) << 6) | rnd(0, 63)) & 0xFFFF
	-- window as in coll_log.lua
	local y = (a6 - 0x340 - a2 + aa) & 0xFFFF
	local i0 = ((y - 0x3800) & 0xFFFF) >> 9
	local x = (a4 - 0x1C0 + a8) & 0xFFFF
	local col0 = (x >> 9) & 0x3F
	local density = ({0.03, 0.08, 0.15, 0.3, 0.45, 0.6})[rnd(1, DMAX or 4)]
	local cells = {}
	local win = {}
	for i = i0 - 7, i0 + 10 do
		local base = 0x4000 + i * 64 + col0 - 3      -- WRAM offset ($7E:xxxx)
		local hx = {}
		for j = 0, 9 do
			local o = base + j
			cells[#cells + 1] = {o, emu.read(o, W)}
			local v = cellbyte(density)
			emu.write(o, v, W)
			hx[#hx + 1] = string.format("%02X", v)
		end
		win[#win + 1] = string.format("%06X:%s", 0x7E0000 + base, table.concat(hx))
	end
	saved = {w16(0xA2), w16(0xA4), w16(0xA6), w16(0xA8), w16(0xAA), cells}
	s16(0xA2, a2); s16(0xA4, a4); s16(0xA6, a6); s16(0xA8, a8); s16(0xAA, aa)
	pend = string.format("%d %06X %04X %04X %04X %04X %04X %04X | WIN %s", um.frame, 0,
		w16(0xA0), a2, a4, a6, a8, aa, table.concat(win, ","))
	passes = 0
	ntest = ntest + 1
end)
on(0x818BC2, function() if pend then passes = passes + 1 end end)
on(0x818FF6, function()
	if not pend then return end
	um.out("fuzz_8b82.txt", string.format("%s | OUT %04X %04X %04X %04X %04X %04X %d", pend,
		w16(0xCA), w16(0xA2), w16(0xA4), w16(0xA6), w16(0xA8), w16(0xAA), passes))
	pend = nil
	for _, c in ipairs(saved[6]) do emu.write(c[1], c[2], W) end
	s16(0xA2, saved[1]); s16(0xA4, saved[2]); s16(0xA6, saved[3]); s16(0xA8, saved[4]); s16(0xAA, saved[5])
	s16(0xCA, 0x8000)
	saved = nil
	if ntest >= NTEST then um.stop(0) end
end)

um.on_frame(function(f)
	if f >= 26000 then um.stop(0) end
end)
