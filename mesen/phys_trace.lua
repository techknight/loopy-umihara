-- Umihara Kawase for the Casio Loopy
-- Copyright (C) 2026 Derek Quenneville
-- SPDX-License-Identifier: GPL-2.0-or-later
--
-- phys_trace.lua: follow the attract demo (field $27) from power-on with no
-- input and log, every frame while $0204 bit 8 (playback) is set, the player
-- and fishing-line cells identified in docs/physics.md:
--   player  $0400-$043F  (80:972F)
--   line    $0600-$0630  (80:BEA2), node array $0500 + $10*n (80:C84B)
--   camera  $0210/$0212/$0218/$021A (80:B25B)
-- Also logs, through exec callbacks, the order in which the per-frame
-- routines of the field loop 80:877B run on one frame, to check the call
-- order read from 80:8795-87D2.
-- Output: ref/phys/phys_trace.txt, ref/phys/nodes.txt, ref/phys/order.txt,
--         screenshots/phys/*.png
-- Verification only (docs/methodology.md): values here check the reading.

local MAXF = STOP_FRAME or 3200
local was = false
local start = nil

local P = {0x400,0x402,0x404,0x406,0x408,0x40A,0x40C,0x40E,0x420,0x424,0x426,0x428,
	0x42A,0x42C,0x42E,0x434,0x436,0x438,0x43A,0x43C}
local L = {0x600,0x602,0x604,0x606,0x608,0x60A,0x60C,0x60E,0x610,0x612,0x614,0x616,
	0x61C,0x61E,0x620,0x62A}

local function hdr()
	local t = {"# frame d 0240 0244"}
	for _, a in ipairs(P) do t[#t + 1] = string.format("%04X", a) end
	for _, a in ipairs(L) do t[#t + 1] = string.format("%04X", a) end
	t[#t + 1] = "0210 0212 0218 021A"
	return table.concat(t, " ")
end
um.out("phys/phys_trace.txt", hdr())
um.out("phys/nodes.txt", "# frame d n [x y ox oy flags len]...  (nodes $0500+$10*i, i=0..$0600/$10)")

-- call order on a sample of frames
local ORDER = {
	[0x80EA95]="EA95 start/pause", [0x808B34]="8B34 pad", [0x8280C5]="82:80C5",
	[0x80972F]="972F player", [0x80B25B]="B25B camera", [0x81CBD0]="81:CBD0",
	[0x819AA0]="81:9AA0 actors", [0x81DA2E]="81:DA2E", [0x80BEA2]="BEA2 line",
	[0x809036]="9036 oam init", [0x80A4E1]="A4E1 player sprite", [0x81E72A]="81:E72A",
	[0x81E770]="81:E770", [0x828132]="82:8132", [0x809048]="9048 oam end",
	[0x80B604]="B604 line sprite", [0x80E990]="E990", [0x80E5D8]="E5D8",
	[0x81D298]="81:D298", [0x80C84B]="C84B line solve", [0x80A37C]="A37C line pull",
	[0x818B82]="81:8B82 body collide", [0x80A7EA]="A7EA door", [0x8091AB]="91AB hit",
}
local order_frames = {}
local cur = nil
for addr, name in pairs(ORDER) do
	emu.addMemoryCallback(function()
		if cur then cur[#cur + 1] = name end
	end, emu.callbackType.exec, addr, addr, emu.cpuType.snes, emu.memType.snesMemory)
end

um.on_frame(function(f)
	local p = (um.r16(0x204) & 0x0100) ~= 0
	if cur and #cur > 0 then
		um.out("phys/order.txt", string.format("%d %s", f - 1, table.concat(cur, " > ")))
	end
	cur = nil
	if p and not was then
		start = f
		um.out("phys/phys_trace.txt", string.format("# playback starts at frame %d", f))
		um.shot(string.format("phys/start_f%05d.png", f))
	end
	if p then
		local d = f - start
		local t = {string.format("%d %d %04X %04X", f, d, um.r16(0x240), um.r16(0x244))}
		for _, a in ipairs(P) do t[#t + 1] = string.format("%04X", um.r16(a)) end
		for _, a in ipairs(L) do t[#t + 1] = string.format("%04X", um.r16(a)) end
		t[#t + 1] = string.format("%04X %04X %04X %04X", um.r16(0x210), um.r16(0x212),
			um.r16(0x218), um.r16(0x21A))
		um.out("phys/phys_trace.txt", table.concat(t, " "))
		if (um.r16(0x608) & 0x8000) ~= 0 then
			local n = um.r16(0x600) // 0x10
			local q = {string.format("%d %d %d", f, d, n)}
			for i = 0, n do
				local b = 0x500 + 0x10 * i
				q[#q + 1] = string.format("[%04X %04X %04X %04X %04X %04X]", um.r16(b), um.r16(b + 2),
					um.r16(b + 4), um.r16(b + 6), um.r16(b + 8), um.r16(b + 10))
			end
			um.out("phys/nodes.txt", table.concat(q, " "))
		end
		if d % 30 == 0 then
			um.shot(string.format("phys/d%05d.png", d))
		end
		if d % 200 == 5 then cur = {} end
	end
	if was and not p then
		um.out("phys/phys_trace.txt", string.format("# playback ends at frame %d", f))
		um.stop(0)
	end
	was = p
	if f >= MAXF then um.stop(0) end
end)
