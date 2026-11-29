-- Umihara Kawase for the Casio Loopy
-- Copyright (C) 2026 Derek Quenneville
-- SPDX-License-Identifier: GPL-2.0-or-later
--
-- exec_db.lua: the data bank register (DB) each instruction runs with, on
-- the original. Absolute addressing reads and writes through DB, so the
-- translated code tests it at run time (src/snes/bus.h, "!(DB & 0x40)");
-- where an instruction only ever runs with one bank, the generator can pick
-- the form directly (tools/db_from_exec.py -> tools/um_db.txt), with a host
-- build trap for anything else, exactly as the M/X widths are handled.
--
--   --define STOP_FRAME=3000
-- Output: ref/exec_db.txt, "addr db[,db...]" (bank-normalised addresses).
--
-- Only PLB, MVN and MVP change DB, so the script keeps the current value and
-- reads the CPU state only after one of those has run: asking for the state
-- on every instruction is far too slow (Mesen stops the script).
-- Verification input only: it says which values occur, never what the code
-- means (docs/methodology.md).

local MAXF = STOP_FRAME or 3000
local BUS = emu.memType.snesMemory
local seen = {}
local op = {}
local curdb = 0
local pending = true      -- read DB at the first instruction, then after PLB/MVN/MVP

local function hit(addr)
	local a = addr & 0x7FFFFF

	if pending then
		curdb = emu.getState()["cpu.dbr"]
		pending = false
	end
	local t = seen[a]
	if t == nil then
		seen[a] = { [curdb] = true }
	else
		t[curdb] = true
	end
	local o = op[a]
	if o == nil then
		o = emu.read(addr, BUS)   -- a code byte in ROM: no side effects
		op[a] = o
	end
	if o == 0xAB or o == 0x54 or o == 0x44 then
		pending = true
	end
end

emu.addMemoryCallback(function(addr) hit(addr) end, emu.callbackType.exec,
	0x008000, 0x3FFFFF, emu.cpuType.snes, emu.memType.snesMemory)
emu.addMemoryCallback(function(addr) hit(addr) end, emu.callbackType.exec,
	0x808000, 0xBFFFFF, emu.cpuType.snes, emu.memType.snesMemory)

um.on_frame(function(f)
	if f < MAXF then return end
	local addrs = {}
	for a in pairs(seen) do addrs[#addrs + 1] = a end
	table.sort(addrs)
	for _, a in ipairs(addrs) do
		local vals = {}
		for db in pairs(seen[a]) do vals[#vals + 1] = string.format("%02X", db) end
		table.sort(vals)
		um.out("exec_db.txt", string.format("%06X %s", a, table.concat(vals, ",")))
	end
	um.stop(0)
end)
