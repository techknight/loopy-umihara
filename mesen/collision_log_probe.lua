-- Umihara Kawase for the Casio Loopy
-- Copyright (C) 2026 Derek Quenneville
-- SPDX-License-Identifier: GPL-2.0-or-later
--
-- collision_log_probe.lua: verification log for the collision routines in
-- bank $81, cited by docs/physics.md §4 "Collision verification".
-- Attract demo(s) from power-on, no input. Check the output with
-- tools/physcheck/collision_verify.py <ref>/re-physics/collision.
--   python tools/mesen_run.py mesen/collision_log_probe.lua --ref <ref>/re-physics/collision
-- For every call of 81:8B82: inputs $A0-$AA, the return address, a window
-- of the map around the body, and the outputs at 81:8FF6 ($CA, $A2-$AA,
-- number of passes through 81:8BC2). For 81:89C0 and the pixel queries:
-- inputs, outputs and a small map window. Verification only.
--
--   --define STOP_FRAME=n   (default 9000)
-- Output: <ref>/coll_8b82.txt, coll_89c0.txt, coll_q.txt, coll_7f.txt

local MAXF = STOP_FRAME or 9000
local QCAP = QCAP or 3000
local W = emu.memType.snesWorkRam
local BUS = emu.memType.snesMemory
local CPU = emu.cpuType.snes

local function w16(a) return emu.read(a, W) | (emu.read(a + 1, W) << 8) end
-- WRAM offset of a $7E/$7F bus address
local function wo(a24) return a24 - 0x7E0000 end

local function seg(a24, n)
	local t = {}
	for i = 0, n - 1 do
		local o = wo(a24 + i)
		if o >= 0 and o < 0x20000 then
			t[#t + 1] = string.format("%02X", emu.read(o, W))
		else
			t[#t + 1] = "--"
		end
	end
	return string.format("%06X:%s", a24, table.concat(t))
end

local function on(addr, fn)
	emu.addMemoryCallback(fn, emu.callbackType.exec, addr, addr, CPU, BUS)
end

-- ------------------------------------------------------------ 81:8B82
local pend = nil
local passes = 0
on(0x818B82, function()
	local st = emu.getState()
	local sp = st["cpu.sp"]
	local ret = emu.read(sp + 1, BUS) | (emu.read(sp + 2, BUS) << 8) | (emu.read(sp + 3, BUS) << 16)
	local a2, a4, a6, a8, aa = w16(0xA2), w16(0xA4), w16(0xA6), w16(0xA8), w16(0xAA)
	local y = (a6 - 0x340 - a2 + aa) & 0xFFFF
	local i0 = ((y - 0x3800) & 0xFFFF) >> 9
	local x = (a4 - 0x1C0 + a8) & 0xFFFF
	local col0 = (x >> 9) & 0x3F
	local rows = {}
	if i0 <= 0x47 then
		for i = i0 - 7, i0 + 10 do rows[#rows + 1] = i end
	else
		for i = 0, 12 do rows[#rows + 1] = i end
		for i = 0x3E, 0x4A do rows[#rows + 1] = i end
	end
	local win = {}
	for _, i in ipairs(rows) do
		if i >= 0 and i <= 0x5F then
			win[#win + 1] = seg(0x7E4000 + i * 64 + col0 - 3, 10)
		end
	end
	pend = string.format("%d %06X %04X %04X %04X %04X %04X %04X", um.frame, ret,
		w16(0xA0), a2, a4, a6, a8, aa)
	pend = pend .. " | WIN " .. table.concat(win, ",")
	passes = 0
end)
on(0x818BC2, function() passes = passes + 1 end)
on(0x818FF6, function()
	if not pend then return end
	um.out("coll_8b82.txt", string.format("%s | OUT %04X %04X %04X %04X %04X %04X %d", pend,
		w16(0xCA), w16(0xA2), w16(0xA4), w16(0xA6), w16(0xA8), w16(0xAA), passes))
	pend = nil
end)

-- ------------------------------------------------------------ 81:89C0
local pb = nil
local nb = 0
on(0x8189C0, function()
	if nb >= QCAP then return end
	local a2, a4, a6 = w16(0xA2), w16(0xA4), w16(0xA6)
	local e = (a6 - 0x4380 - a2) & 0xFFFF
	local i0 = (e >> 9) + 4
	local col0 = (((a4 - 0x1C0) & 0xFFFF) >> 9) & 0x3F
	local win = {}
	if e >= 0x8000 then
		win[#win + 1] = seg(0x7F4000, 0x140)
		for i = 0x44, 0x49 do win[#win + 1] = seg(0x7E4000 + i * 64 + col0 - 1, 6) end
	else
		for i = i0 - 1, i0 + 6 do
			if i >= 0 and i <= 0x5F then win[#win + 1] = seg(0x7E4000 + i * 64 + col0 - 1, 6) end
		end
	end
	pb = string.format("%d %04X %04X %04X | WIN %s", um.frame, a2, a4, a6, table.concat(win, ","))
end)
local function b_out()
	if not pb then return end
	local a = emu.getState()["cpu.a"]
	um.out("coll_89c0.txt", string.format("%s | OUT %04X", pb, a))
	pb = nil
	nb = nb + 1
end
on(0x818A6D, b_out)
on(0x818B48, b_out)

-- ------------------------------------------------------------ queries
local QS = {
	{0x818800, 0x81884F, "8800"}, {0x818858, 0x8188A5, "8858"},
	{0x8188A6, 0x8188CE, "88A6"}, {0x8188CF, 0x818923, "88CF"},
	{0x818924, 0x8189A7, "8924"},
}
local qn = {}
for _, q in ipairs(QS) do
	local name = q[3]
	qn[name] = 0
	local qp = nil
	on(q[1], function()
		if qn[name] >= QCAP then return end
		local st = emu.getState()
		local x, y = st["cpu.x"], st["cpu.y"]
		local win = {}
		if name == "8800" or name == "8858" then
			local yy = y
			if yy >= 0x200 then
				if (yy & 0x8000) ~= 0 then yy = 0xFFFF else yy = 0x200 end
			end
			yy = (yy + 0x20) & 0xFFFF
			local idx = ((x & 0x1F8) >> 3) + ((yy >> 3) * 64)
			win[#win + 1] = seg(0x7E4000 + idx - 1, 4)
		elseif name == "88A6" then
			local yy = y
			if yy >= 0x200 then
				if (yy & 0x8000) ~= 0 then yy = 0 else yy = 0x1FF end
			end
			local idx = ((x & 0x1F8) >> 3) + (((yy & 0x1F8) >> 3) * 64)
			win[#win + 1] = seg(0x7E4100 + idx - 1, 4)
		else
			local xx = x
			if name == "8924" then xx = (x - 0x1C0) & 0xFFFF end
			local t = (y - 0x4000) & 0xFFFF
			if t >= 0x8000 then
				if (t & 0x4000) ~= 0 then t = 0 else t = 0x7FC0 end
			end
			local idx = (((xx & 0x7E00) >> 8) | ((t & 0x7E00) >> 2)) >> 1
			win[#win + 1] = seg(0x7E4100 + idx - 1, 5)
		end
		qp = string.format("%s %d %04X %04X | WIN %s", name, um.frame, x, y, table.concat(win, ","))
	end)
	on(q[2], function()
		if not qp then return end
		local st = emu.getState()
		um.out("coll_q.txt", string.format("%s | OUT %04X %04X %04X", qp,
			st["cpu.a"], st["cpu.x"], st["cpu.y"]))
		qp = nil
		qn[name] = qn[name] + 1
	end)
end

-- ------------------------------------------------------------ $7F:4000
um.on_frame(function(f)
	if f % 1000 == 0 then
		um.out("coll_7f.txt", string.format("%d %s", f, seg(0x7F4000, 0x140)))
	end
	if f >= MAXF then um.stop(0) end
end)
