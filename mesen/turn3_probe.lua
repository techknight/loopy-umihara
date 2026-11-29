-- Umihara Kawase for the Casio Loopy
-- Copyright (C) 2026 Derek Quenneville
-- SPDX-License-Identifier: GPL-2.0-or-later
--
-- turn3_probe.lua: the attract demo (field $27) from power-on with no input,
-- as mesen/phys_trace.lua runs it. On demo frames FROM..TO (power-on frame
-- numbers, the same as ref/phys/nodes.txt; defaults 2340..2600) it logs each
-- step of the lure orientation of the line solver (docs/physics.md §5
-- "Lure orientation (80:DA07-DC34)"):
--   O  80:DA07 entry, with st = $0608 & $E000
--   T  80:DB23 TURN3          B  80:DB75 TURN3 blocked start
--   C  80:DBC9 TURN3 cut      F  80:DBDA FREE after the escape loop
--   U  80:DBDB FREE (also reached from the unblocked start, 80:DB73)
--   S  80:DC1A STORE, A       P  80:D2FF probe, A, and its result
--      (carry at the RTS 80:D371 / 80:D37C) with the pixel $C0/$C2
-- and at the end of each of those frames: the PC of the end-of-frame
-- snapshot, $0250, $0608, $0508, nodes 0-2 and the 5 x 5 map cells around
-- node 0's cell ($7E:4100 + 64 * row + column).
-- Checks docs/physics.md §5 "Census coverage and checks": the 11 TURN3
-- frames and frame 2596 of ref/phys/nodes.txt.
-- Output: <ref>/turn3/turn3.txt (run with tools/mesen_run.py --ref).
-- Verification only (docs/methodology.md).

local FROM = FROM or 2340
local TO = TO or 2600
local OUT = "turn3/turn3.txt"

local function on() local f = um.frame + 1; return f >= FROM and f <= TO end

local function hook(addr, fn)
	emu.addMemoryCallback(function()
		if on() then fn() end
	end, emu.callbackType.exec, addr, addr, emu.cpuType.snes, emu.memType.snesMemory)
end

local function ev(text) um.out(OUT, string.format("%d %s", um.frame + 1, text)) end

hook(0x80DA07, function() ev(string.format("O st=%04X", um.r16(0x608) & 0xE000)) end)
hook(0x80DB23, function() ev("T") end)
hook(0x80DB75, function() ev("B") end)
hook(0x80DBC9, function() ev("C") end)
hook(0x80DBDA, function() ev("F") end)
hook(0x80DBDB, function() ev("U") end)
hook(0x80DC1A, function() ev(string.format("S A=%02X", emu.getState()["cpu.a"] & 0xFF)) end)
hook(0x80D2FF, function() ev(string.format("P A=%02X", emu.getState()["cpu.a"] & 0xFF)) end)
local function probe_end()
	local s = emu.getState()
	ev(string.format("p carry=%d C0=%04X C2=%04X", s["cpu.ps"] & 1, um.r16(0xC0), um.r16(0xC2)))
end
hook(0x80D371, probe_end)
hook(0x80D37C, probe_end)

um.out(OUT, "# frame event ... / frame END pc f250 0608 0508 n0(x y) n1(x y) n2(x y) cells(row-2..row+2, col-2..col+2)")

um.on_frame(function(f)
	if f >= FROM and f <= TO and (um.r16(0x608) & 0x8000) ~= 0 then
		local s = emu.getState()
		local x, y = um.r16(0x500), um.r16(0x502)
		local t = {string.format("%d END pc=%02X%04X f250=%04X 0608=%04X 0508=%04X n0=%04X,%04X n1=%04X,%04X n2=%04X,%04X",
			f, s["cpu.k"], s["cpu.pc"], um.r16(0x250), um.r16(0x608), um.r16(0x508), x, y,
			um.r16(0x510), um.r16(0x512), um.r16(0x520), um.r16(0x522))}
		local cr, cc = (y >> 3) & 0x3F, (x >> 3) & 0x3F
		for r = cr - 2, cr + 2 do
			local row = {}
			for c = cc - 2, cc + 2 do
				if r >= 0 and r < 64 and c >= 0 and c < 64 then
					row[#row + 1] = string.format("%02X", um.r8(0x4100 + 64 * r + c))
				else
					row[#row + 1] = "--"
				end
			end
			t[#t + 1] = table.concat(row, " ")
		end
		um.out(OUT, table.concat(t, " | "))
	end
	if f > TO then um.stop(0) end
end)
