-- Umihara Kawase for the Casio Loopy
-- Copyright (C) 2026 Derek Quenneville
-- SPDX-License-Identifier: GPL-2.0-or-later
--
-- writers_probe.lua: verification run for docs/disasm.md (top level, $0201,
-- $0226-$022D, $0238-$023B writers). Logs every distinct (cell, PC) that
-- writes those cells (Mesen reports the PC after the writing instruction),
-- the top-level state entries, S and $1E40 at the title dispatch 80:8503,
-- and IRQ counts. Input is put into $0240 at 80:8134 (as wram_trace.lua);
-- some state is forced (time, exit) to reach death, ending and game over.
-- Output: <ref>/writers.txt
local W = emu.memType.snesWorkRam
local OUT = "writers.txt"
local frame = 0
local seen = {}
local order = {}
local function note(a, v)
	local s = emu.getState()
	local key = string.format("%04X %02X:%04X", a & 0xFFFF, s["cpu.k"], s["cpu.pc"])
	local e = seen[key]
	if not e then
		e = { n = 0, first = frame, vals = {} , nv = 0}
		seen[key] = e
		order[#order + 1] = key
	end
	e.n = e.n + 1
	if not e.vals[v] and e.nv < 8 then e.vals[v] = true; e.nv = e.nv + 1 end
end
emu.addMemoryCallback(note, emu.callbackType.write, 0x0201, 0x0201, emu.cpuType.snes, W)
emu.addMemoryCallback(note, emu.callbackType.write, 0x0226, 0x022D, emu.cpuType.snes, W)
emu.addMemoryCallback(note, emu.callbackType.write, 0x0238, 0x023B, emu.cpuType.snes, W)

local function log(t) um.out(OUT, string.format("f%05d %s", frame, t)) end

-- pad schedule: list of {from, to, word}
local pads = { { 420, 425, 0x1000 } }
local function press(at, len, word) pads[#pads + 1] = { at, at + len - 1, word } end
emu.addMemoryCallback(function()
	local v = 0
	for _, p in ipairs(pads) do
		if frame + 1 >= p[1] and frame + 1 <= p[2] then v = v | p[3] end
	end
	emu.write(0x240, v & 0xFF, W)
	emu.write(0x241, v >> 8, W)
	emu.write(0x242, 0, W)
	emu.write(0x243, 0, W)
end, emu.callbackType.exec, 0x808134, 0x808134)

local function on(addr, name, fn)
	emu.addMemoryCallback(function()
		log(name)
		if fn then fn() end
	end, emu.callbackType.exec, addr, addr)
end

local titles, fields = 0, 0
local force_exit_at = -1
on(0x82D9BD, "boot 82:D9BD")
on(0x80EBC6, "title 80:EBC6", function()
	titles = titles + 1
	if titles == 2 then
		press(frame + 60, 6, 0x0400)
		press(frame + 90, 6, 0x1000)
	end
	if titles == 4 then finish() end
end)
on(0x808503, "dispatch 80:8503", function()
	local s = emu.getState()
	log(string.format("  A=%04X S=%04X K=%02X $1E3D-$1E41=%s", s["cpu.a"], s["cpu.sp"], s["cpu.k"],
		um.hex(0x1E3D, 5)))
end)
on(0x8088B2, "attract 80:88B2")
on(0x808840, "replay menu 80:8840", function() press(frame + 150, 6, 0x8000) end)
on(0x808522, "new game 80:8522")
on(0x80855A, "pass 80:855A", function()
	log(string.format("  $025B=%02X $025A=%02X $0252=%04X $0204=%04X", um.r8(0x25B), um.r8(0x25A),
		um.r16(0x252), um.r16(0x204)))
end)
on(0x8085C2, "exit 80:85C2", function()
	emu.write(0x025B, 0x26, W)
	emu.write(0x043B, 0x00, W)
	log("  forced $025B=26 $043B=0")
end)
on(0x808618, "ending 80:8618")
on(0x82DC3A, "game over 82:DC3A")
on(0x82C838, "field intro 82:C838")
on(0x82CAA4, "pre-play 82:CAA4")
on(0x80EAC6, "pause 80:EAC6")
on(0x80EB1B, "unpause 80:EB1B")
on(0x80ABCD, "never")
on(0x808778, "field loop start 80:8778", function()
	fields = fields + 1
	if fields == 1 then
		press(frame + 60, 6, 0x1000)
		press(frame + 180, 6, 0x1000)
		local t = frame + 300
		um.on_frame(function(f)
			if f == t then emu.write(0x026E, 0x02, W); emu.write(0x026F, 0x00, W); log("  forced time 0:02") end
		end)
	elseif fields == 2 then
		force_exit_at = frame + 120
	end
end)
emu.addMemoryCallback(function()
	if force_exit_at >= 0 and frame >= force_exit_at then
		force_exit_at = -1
		local v = um.r16(0x202) | 0xC000
		emu.write(0x202, v & 0xFF, W)
		emu.write(0x203, v >> 8, W)
		log("  forced $0202 |= C000")
	end
end, emu.callbackType.exec, 0x8087D6, 0x8087D6)

local irq = 0
local irqvals = {}
emu.addMemoryCallback(function()
	irq = irq + 1
	local v = um.r8(0xBC0)
	irqvals[v] = (irqvals[v] or 0) + 1
end, emu.callbackType.exec, 0x808453, 0x808453)

um.on_frame(function(f)
	frame = f
	if f >= 21000 then finish() end
end)

function finish()
	log(string.format("end: frame %d, IRQ writes %d", frame, irq))
	for v, n in pairs(irqvals) do log(string.format("  $0BC0=%02X at IRQ: %d", v, n)) end
	for _, k in ipairs(order) do
		local e = seen[k]
		local vs = {}
		for v in pairs(e.vals) do vs[#vs + 1] = string.format("%02X", v) end
		table.sort(vs)
		um.out(OUT, string.format("W %s n=%d first=f%05d vals=%s", k, e.n, e.first, table.concat(vs, ",")))
	end
	um.stop(0)
end
