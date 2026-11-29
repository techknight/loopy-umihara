-- Umihara Kawase for the Casio Loopy
-- Copyright (C) 2026 Derek Quenneville
-- SPDX-License-Identifier: GPL-2.0-or-later
--
-- line_pull_check.lua: verification of docs/physics.md §5 "Line pull on the
-- player" (80:A37C) and of the lag frames named in "Verification", on the
-- attract demo (field $27, no input) like mesen/phys_trace.lua.
--   python tools/mesen_run.py mesen/line_pull_check.lua --ref <ref>/re-physics/main
-- then tools/physcheck/line_pull_model.py <ref>/re-physics/main/pull.txt.
--   At 80:A37C entry: the inputs the routine reads.
--   At 80:A444 (after STX $042C / STY $042E): the outputs.
--   At 80:A375 (no pull): a zero record.
--   At every endFrame while the demo plays: the CPU's PC and the NMI
--   counter $0200, the field counter $0250, $0602 and the node lengths,
--   to see whether a snapshot is taken in the middle of a game frame.
-- Output: <ref>/pull.txt, <ref>/frames.txt
-- Verification only (docs/methodology.md).

local MAXF = STOP_FRAME or 3020
local BUS = emu.memType.snesMemory
local was = false
local playing = false

local function w(a) return um.r16(a) end

local function node(i)
	local b = 0x500 + 0x10 * i
	return string.format("%04X,%04X", w(b), w(b + 2))
end

emu.addMemoryCallback(function()
	if not playing then return end
	local n = w(0x600) // 0x10
	um.out("pull.txt", string.format(
		"IN %d f250=%04X 0608=%04X 0602=%04X 0604=%04X 0600=%04X 060C=%04X 060E=%04X nN=%s nN1=%s A0=%04X F8=%04X A8=%04X AA=%04X",
		um.frame, w(0x250), w(0x608), w(0x602), w(0x604), w(0x600), w(0x60C), w(0x60E),
		node(n), node(n + 1), w(0xA0), w(0xF8), w(0xA8), w(0xAA)))
end, emu.callbackType.exec, 0x80A37C, 0x80A37C, emu.cpuType.snes, BUS)

emu.addMemoryCallback(function()
	if not playing then return end
	um.out("pull.txt", string.format("OUT %d 042C=%04X 042E=%04X", um.frame, w(0x42C), w(0x42E)))
end, emu.callbackType.exec, 0x80A444, 0x80A444, emu.cpuType.snes, BUS)

-- 80:A3DB JSL 80:8F18: A = angle from 80:8D00; 80:A3DF: X = cos, Y = sin
emu.addMemoryCallback(function()
	if not playing then return end
	local s = emu.getState()
	um.out("pull.txt", string.format("ANG %d a=%04X", um.frame, s["cpu.a"] or 0))
end, emu.callbackType.exec, 0x80A3DB, 0x80A3DB, emu.cpuType.snes, BUS)

emu.addMemoryCallback(function()
	if not playing then return end
	local s = emu.getState()
	um.out("pull.txt", string.format("SC %d x=%04X y=%04X e=%04X", um.frame, s["cpu.x"] or 0,
		s["cpu.y"] or 0, emu.read(((s["cpu.sp"] or 0) + 1) & 0xFFFF, emu.memType.snesWorkRam)
		| (emu.read(((s["cpu.sp"] or 0) + 2) & 0xFFFF, emu.memType.snesWorkRam) << 8)))
end, emu.callbackType.exec, 0x80A3DF, 0x80A3DF, emu.cpuType.snes, BUS)

emu.addMemoryCallback(function()
	if not playing then return end
	um.out("pull.txt", string.format("ZERO %d", um.frame))
end, emu.callbackType.exec, 0x80A375, 0x80A375, emu.cpuType.snes, BUS)

um.on_frame(function(f)
	local p = (um.r16(0x204) & 0x0100) ~= 0
	playing = p
	if p then
		local s = emu.getState()
		local pc = ((s["cpu.k"] or 0) << 16) | (s["cpu.pc"] or 0)
		local t = {string.format("%d pc=%06X n200=%02X f250=%04X 0602=%04X 0600=%04X 0608=%04X",
			f, pc, um.r8(0x200), w(0x250), w(0x602), w(0x600), w(0x608))}
		if (w(0x608) & 0x8000) ~= 0 then
			local n = w(0x600) // 0x10
			for i = 0, n do t[#t + 1] = string.format("%04X", w(0x50A + 0x10 * i)) end
		end
		um.out("frames.txt", table.concat(t, " "))
	end
	if was and not p then um.stop(0) end
	was = p
	if f >= MAXF then um.stop(0) end
end)
