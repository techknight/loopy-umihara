-- Umihara Kawase for the Casio Loopy
-- Copyright (C) 2026 Derek Quenneville
-- SPDX-License-Identifier: GPL-2.0-or-later
--
-- gimmick_probe.lua: verification of the field-object ("gimmick") handlers
-- read from 82:8037-82:A75A, cited by docs/physics.md §4 "Field objects
-- (gimmicks)", "Verification". Verification only.
--   python tools/mesen_run.py mesen/gimmick_probe.lua --define FIELDS=0F,25,32,0E,24,09,08,04
--       --define D=240 --ref <ref>/re-physics/gimmicks
--
-- Power-on, no input of ours (the attract demo's own input drives the
-- player). At 80:88BB (demo stored its field in $025B) the field under test
-- is forced, as mesen/comp_probe.lua does. At 80:8757 (end of field set-up,
-- after 82:8097 at 80:8734) dump:
--   kind tables $0440-$047F, object types/pointers $0660-$067F,
--   pool $0680-$06FF, workspace $0700-$07DF, $7E:5800-$58FF, cell map.
-- Then for D frames: one line per frame with $0250, $0202, $0400,
-- $0440-$047F and workspace words +0..+6 of slots 1-7.
-- Cell map again at d = 1, 2, 3, 4, 60, D.
-- 82:924E (ids $10/$11, "no step" path): log X, word WRAM[$0000+X], $8A.
--
-- Defines: FIELDS="0F,25,..." (hex), D=frames to log (default 300).

local WRAM = emu.memType.snesWorkRam
local BUS = emu.memType.snesMemory

local function hexrange(a, n)
	local t = {}
	for i = 0, n - 1 do t[#t + 1] = string.format("%02X", emu.read(a + i, WRAM)) end
	return table.concat(t)
end

local list = {}
for h in string.gmatch(FIELDS or "0F", "[^,]+") do list[#list + 1] = tonumber(h, 16) end
local DUR = D or 300
local idx = 1
local cur = list[idx]
local loaded = nil
local armed = 0
local n924e = 0

local function tag() return string.format("f%02X", cur) end

local function dump_cells(label)
	local t = tag() .. "_cells.txt"
	um.out(t, string.format("# %s frame %d", label, um.frame))
	for a = 0x4000, 0x51FF, 64 do
		um.out(t, string.format("%04X %s", a, hexrange(a, 64)))
	end
end

emu.addMemoryCallback(function()
	emu.write(0x025B, cur, WRAM)
	armed = um.frame
end, emu.callbackType.exec, 0x8088BB)

emu.addMemoryCallback(function()
	loaded = um.frame
	n924e = 0
	local t = tag() .. "_setup.txt"
	um.out(t, string.format("# field %02X set-up done at 80:8757, frame %d", cur, um.frame))
	um.out(t, "0440 " .. hexrange(0x0440, 0x40))
	um.out(t, "0660 " .. hexrange(0x0660, 0x20))
	um.out(t, "0680 " .. hexrange(0x0680, 0x80))
	for a = 0x0700, 0x07DF, 32 do um.out(t, string.format("%04X %s", a, hexrange(a, 32))) end
	for a = 0x5800, 0x58FF, 64 do um.out(t, string.format("%04X %s", a, hexrange(a, 64))) end
	dump_cells("setup")
end, emu.callbackType.exec, 0x808757)

emu.addMemoryCallback(function()
	if n924e >= 40 then return end
	n924e = n924e + 1
	local s = emu.getState()
	local x = s["cpu.x"]
	um.out("dp924E.txt", string.format("field %02X frame %d X=%04X word[$0000+X]=%04X $8A=%04X $92=%04X",
		cur, um.frame, x, um.r16(x & 0xFFFF), um.r16(0x8A), um.r16(0x92)))
end, emu.callbackType.exec, 0x82924E)

local function next_field()
	idx = idx + 1
	if idx > #list then um.stop(0) return end
	cur = list[idx]
	loaded = nil
	armed = 0
	emu.reset()
end

um.on_frame(function(f)
	if loaded then
		local d = f - loaded
		if d >= 1 and d <= DUR then
			local w = {}
			for s = 0, 6 do
				local b = 0x0700 + 0x20 * s
				w[#w + 1] = string.format("%04X.%04X.%04X.%04X", um.r16(b), um.r16(b + 2), um.r16(b + 4), um.r16(b + 6))
			end
			um.out(tag() .. "_frames.txt", string.format("d=%d f0250=%04X w0202=%04X w0400=%04X k=%s ws=%s",
				d, um.r16(0x0250), um.r16(0x0202), um.r16(0x0400), hexrange(0x0440, 0x40), table.concat(w, " ")))
		end
		if d == 1 or d == 2 or d == 3 or d == 4 or d == 60 or d == DUR then
			dump_cells(string.format("d=%d", d))
			if d == 60 or d == DUR then
				local t = tag() .. "_setup.txt"
				um.out(t, string.format("# d=%d frame %d", d, f))
				um.out(t, "0680 " .. hexrange(0x0680, 0x80))
				for a = 0x0700, 0x07DF, 32 do um.out(t, string.format("%04X %s", a, hexrange(a, 32))) end
				for a = 0x5800, 0x58FF, 64 do um.out(t, string.format("%04X %s", a, hexrange(a, 64))) end
			end
		end
		if d >= DUR then next_field() return end
	elseif armed > 0 and f - armed > 900 then
		um.out("errors.txt", string.format("field %02X: no load within 900 frames", cur))
		next_field()
	end
	if f > 25000 then um.stop(2) end
end)
