-- Umihara Kawase for the Casio Loopy
-- Copyright (C) 2026 Derek Quenneville
-- SPDX-License-Identifier: GPL-2.0-or-later
--
-- demo_end_probe.lua: which writer ends each built-in attract demo (docs/disasm.md,
-- "Built-in demos"). The attract selection is made to pick demo DEMO as
-- mesen/demo_force.lua does (the random state replaced before 82:AAAA). Logs every
-- execution of the instructions that set $0202 bit 15 (80:8B2B playback end mark,
-- 80:A903 exit, 80:AA2E death, 80:EAAC Start in a demo, 80:EBA5 pause menu) and of
-- 80:A810 (door entered) and 80:91C4 (death start), with the number of playback calls
-- (80:8AEB) and field-loop passes (80:877B) so far, the record pointer and count,
-- and every CPU write of WRAM $0203 (bit 15's byte) during the field loop, by PC.
-- No pad input: the pad cells are forced to 0 at 80:8134.
-- Output: ref/<REF>/demo_end_<n>.txt

local want = DEMO or 0
local OUTF = string.format("demo_end_%d.txt", want)
local W = emu.memType.snesWorkRam
local BUS = emu.memType.snesMemory

local function rng(s)
	local c
	local a = s + 0x8765
	c = (a >> 16) & 1; a = a & 0xFFFF
	local nc = (a >> 15) & 1; a = ((a << 1) | c) & 0xFFFF; c = nc
	a = ((a >> 8) | (a << 8)) & 0xFFFF
	a = a ~ 0xBCDE
	nc = a & 1; a = (a >> 1) | (c << 15); c = nc
	nc = a & 1; a = (a >> 1) | (c << 15); c = nc
	a = a + 0x1969 + c; c = (a >> 16) & 1; a = a & 0xFFFF
	nc = a & 1; a = (a >> 1) | (c << 15); c = nc
	a = a + s + c; a = a & 0xFFFF
	return a
end

emu.addMemoryCallback(function()
	emu.write(0x240, 0, W); emu.write(0x241, 0, W)
	emu.write(0x242, 0, W); emu.write(0x243, 0, W)
end, emu.callbackType.exec, 0x808134, 0x808134, emu.cpuType.snes, BUS)

emu.addMemoryCallback(function()
	local div = um.r16(0x272) + 3
	if div >= 0x100 then div = 0xFF end
	local s = um.r16(0x23E)
	for i = 0, 0xFFFF do
		local t = (s + i) & 0xFFFF
		local r = rng(t)
		local dividend = ((r >> 8) | (r << 8)) & 0xFFFF
		if dividend % div == want then
			emu.write(0x23E, t & 0xFF, W)
			emu.write(0x23F, t >> 8, W)
			um.out(OUTF, string.format("# forced remainder %d at frame %d", want, um.frame + 1))
			return
		end
	end
end, emu.callbackType.exec, 0x82AAAA, 0x82AAAA, emu.cpuType.snes, BUS)

local calls, passes = 0, 0
local infield = false
emu.addMemoryCallback(function() calls = calls + 1 end,
	emu.callbackType.exec, 0x808AEB, 0x808AEB, emu.cpuType.snes, BUS)
emu.addMemoryCallback(function() passes = passes + 1; infield = true end,
	emu.callbackType.exec, 0x80877B, 0x80877B, emu.cpuType.snes, BUS)
-- the same loop runs from bank $00 after an exit through 80:85F1; not in an attract demo
emu.addMemoryCallback(function() passes = passes + 1; infield = true end,
	emu.callbackType.exec, 0x00877B, 0x00877B, emu.cpuType.snes, BUS)

local function state(tag)
	um.out(OUTF, string.format("%d %s: playback calls %d, loop passes %d, ptr %02X:%04X count %04X, 0202=%04X 0204=%04X 043A=%02X 025B=%02X",
		um.frame + 1, tag, calls, passes, um.r8(0x264), um.r16(0x262), um.r16(0x265),
		um.r16(0x202), um.r16(0x204), um.r8(0x43A), um.r8(0x25B)))
end

local watch = {
	[0x808B2B] = "80:8B2B playback end mark (bit 15)",
	[0x80A903] = "80:A903 exit (bits 14+15)",
	[0x80AA2E] = "80:AA2E death sequence end (bit 15)",
	[0x80EAAC] = "80:EAAC Start in a demo (bit 15)",
	[0x80EBA5] = "80:EBA5 pause replay menu (bit 15)",
	[0x80A810] = "80:A810 exit door entered (bit 10)",
	[0x8091C4] = "80:91C4 death starts (bit 10)",
	[0x8087DD] = "80:87DD field loop left",
}
for a, tag in pairs(watch) do
	for _, bank in ipairs({0x000000, 0x800000}) do
		local addr = (a & 0xFFFF) | bank
		emu.addMemoryCallback(function() state(tag) end,
			emu.callbackType.exec, addr, addr, emu.cpuType.snes, BUS)
	end
end

-- every CPU write of WRAM $0203 (bits 8-15 of $0202), by PC, while a demo field runs
local w203 = {}
local outside = false
emu.addMemoryCallback(function() outside = true end,
	emu.callbackType.exec, 0x8087DD, 0x8087DD, emu.cpuType.snes, BUS)
emu.addMemoryCallback(function(addr, value)
	if not infield or outside then return end
	local s = emu.getState()
	local key = string.format("%02X:%04X", s["cpu.k"], s["cpu.pc"])
	w203[key] = (w203[key] or 0) + 1
end, emu.callbackType.write, 0x203, 0x203, emu.cpuType.snes, W)

local left = nil
local done = false
emu.addMemoryCallback(function() if infield and not left then left = um.frame end end,
	emu.callbackType.exec, 0x8087DD, 0x8087DD, emu.cpuType.snes, BUS)

um.on_frame(function(f)
	if left and f == left + 5 then um.shot(string.format("demo_end/demo%d_after_%05d.png", want, f)) end
	if left and f > left + 10 and not done then
		done = true
		local keys = {}
		for k in pairs(w203) do keys[#keys + 1] = k end
		table.sort(keys)
		for _, k in ipairs(keys) do
			um.out(OUTF, string.format("# writes of $0203 from the instruction before %s: %d", k, w203[k]))
		end
		um.stop(0)
	end
	if f >= 12000 then state("timeout"); um.stop(1) end
end)
