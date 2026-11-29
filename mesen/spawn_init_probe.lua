-- Umihara Kawase for the Casio Loopy
-- Copyright (C) 2026 Derek Quenneville
-- SPDX-License-Identifier: GPL-2.0-or-later
--
-- spawn_init_probe.lua: verification for docs/fields.md "Spawn groups": where a
-- spawn attempt that passed the budget test (81:CC13-CC22) is refused.
-- Each attempt (81:CC24 .. 81:CC68) is classified by the furthest
-- checkpoint it reached in 81:CC76 -> 81:CDF0 -> the slot's init:
--   81:CCB2 no free actor slot (81:CCB4)
--   81:CD21 x out of range (81:CD3C-CD3F)
--   81:CDCC no floor cell in 10 rows (Y = 0), off the map (Y != 0, not
--           found), or found but within $C00 of the player (found)
--   81:CDEC 81:CD23 succeeded
--   81:CE71 / 81:CE7A  (81:CE49 path) 81:89C0 free / 81:8B82 bit 15
--   81:CEE2 / 81:CEF0  (81:CEC1 path) 81:94FC free / 81:9324 bit 15
--   81:CC34 spawn made
-- Start is pressed at the title (frames 420-425); FIELDPLAY=n forces the
-- whole play pass (80:855A) to field n. No input after that.
-- Defines: FIELDPLAY=n, TAG=name, MAXF=frames (default 15000)

local W = emu.memType.snesWorkRam
local BUS = emu.memType.snesMemory
local tagn = TAG or "init"
local OUT = tagn .. ".txt"

local function r16(a) return emu.read(a, W) | (emu.read(a + 1, W) << 8) end
local function out(s) um.out(OUT, string.format("%6d ", um.frame + 1) .. s) end

local function hook(addr, fn)
	emu.addMemoryCallback(fn, emu.callbackType.exec, addr, addr, emu.cpuType.snes, BUS)
end

-- pad: forced at 80:8134 (as mesen/wram_trace.lua does)
hook(0x808134, function()
	local f = um.frame + 1
	local v = 0
	if f >= 420 and f < 426 then v = 0x1000 end
	emu.write(0x240, v & 0xFF, W)
	emu.write(0x241, v >> 8, W)
	emu.write(0x242, 0, W)
	emu.write(0x243, 0, W)
end)

hook(0x80855A, function()
	if FIELDPLAY then emu.write(0x25B, FIELDPLAY, W) end
	out(string.format("play pass field %02X", emu.read(0x25B, W)))
end)

-- 81:CB6D: groups set up (the actor types are in place by then)
if not NOCB6D then hook(0x81CB6D, function()
	out(string.format("CB6D field %02X 0480=%s 0490=%s 04C0=%04X", emu.read(0x25B, W),
		um.hex(0x480, 14), um.hex(0x490, 14), r16(0x4C0)))
end) end

-- (an exec hook on 81:CDFE, the JSR ($0002,X), never fired in Mesen 2;
-- 81:CDFD and 81:CE01 do, so the definition is read at 81:CC24 instead)

local cur = nil
local counts = {}
local total = 0

local function mark(name) if cur then cur[name] = true end end

local hits1f, hits24 = 0, 0
local hitsfd, hitsfe = 0, 0
hook(0x81CDFD, function() hitsfd = hitsfd + 1 end)
hook(0x81CE01, function() hitsfe = hitsfe + 1 end)
hook(0x81CC1F, function() hits1f = hits1f + 1 end)
hook(0x81CC24, function()
	hits24 = hits24 + 1
	cur = { grp = r16(0x90) // 2, field = emu.read(0x25B, W) }
	-- the slot's definition $0492[2i] (81:CC36) and its +$02 word
	cur.def = r16(0x492 + 2 * cur.grp)
	cur.init = emu.read(0x810000 + cur.def + 2, BUS) | (emu.read(0x810000 + cur.def + 3, BUS) << 8)
end)
hook(0x81CCB2, function() mark("noslot") end)
hook(0x81CC7B, function() mark("slot") end)
hook(0x81CDF8, function() mark("appear_calls_init") end)
hook(0x81CE49, function() mark("ce49") end)
hook(0x81CEC1, function() mark("cec1") end)
hook(0x81CD21, function() mark("xrange") end)
hook(0x81CD41, function() mark("xok") end)
hook(0x81CDCE, function() mark("found") end)
hook(0x81CDCC, function()
	if not cur then return end
	local s = emu.getState()
	cur.cdcc_y = s["cpu.y"]
	cur.x = r16(0x80); cur.y = r16(0x82)
end)
hook(0x81CDEC, function()
	if not cur then return end
	cur.cd23ok = true
	cur.x = r16(0x80); cur.y = r16(0x82)
end)
hook(0x81CE71, function() mark("body_free") end)
hook(0x81CE7A, function() mark("move_floor") end)
hook(0x81CEE2, function() mark("box_free") end)
hook(0x81CEF0, function() mark("move9324_floor") end)
hook(0x81CC34, function() mark("made") end)

local function classify(c)
	if c.made then
		-- every checkpoint of the path must have been seen
		if not (c.slot and c.appear_calls_init and c.xok and c.found and c.cd23ok) then
			return "made_MISSING_CD23_MARKS"
		end
		if c.ce49 and not (c.body_free and c.move_floor) then return "made_MISSING_CE49_MARKS" end
		if c.cec1 and not (c.box_free and c.move9324_floor) then return "made_MISSING_CEC1_MARKS" end
		return "made"
	end
	if c.noslot then return "no_free_slot" end
	if c.xrange then return "x_out_of_range" end
	if c.cdcc_y ~= nil and not c.cd23ok then
		if c.found then return "too_close" end
		if c.cdcc_y == 0 then return "no_floor_10_rows" end
		return "off_map"
	end
	if c.ce49 then
		if not c.body_free then return "ce49_body_blocked" end
		if not c.move_floor then return "ce49_no_floor" end
	end
	if c.cec1 then
		if not c.box_free then return "cec1_box_blocked" end
		if not c.move9324_floor then return "cec1_no_floor" end
	end
	return "other"
end

local function finish()
	local k = classify(cur)
	local key = string.format("f%02X g%d init %04X %s", cur.field, cur.grp, cur.init or 0, k)
	counts[key] = (counts[key] or 0) + 1
	total = total + 1
	if k == "made" or total <= 300 or k == "other" or k:find("MISSING") or k:find("^ce") or k == "too_close" or k == "no_free_slot" then
		out(string.format("A f%02X g%d %-18s %s def=%04X init=%04X x=%04X y=%04X p=%04X,%04X 04DE=%04X 04C0=%04X",
			cur.field, cur.grp, k, (cur.ce49 and "CE49") or (cur.cec1 and "CEC1") or "-",
			cur.def or 0, cur.init or 0,
			cur.x or 0, cur.y or 0, r16(0x404), r16(0x406), r16(0x4DE), r16(0x4C0)))
	end
end

local errs = 0
hook(0x81CC68, function()
	if not cur then return end
	local ok, e = pcall(finish)
	if not ok then
		errs = errs + 1
		if errs <= 5 then out("ERR " .. tostring(e)) end
	end
	cur = nil
end)

local function summary()
	local keys = {}
	for k in pairs(counts) do keys[#keys + 1] = k end
	table.sort(keys)
	out(string.format("SUMMARY attempts %d (CC1F hits %d, CC24 hits %d, CDFD hits %d, CE01 hits %d)",
		total, hits1f, hits24, hitsfd, hitsfe))
	for _, k in ipairs(keys) do out(string.format("  %-28s %d", k, counts[k])) end
end

um.on_frame(function(f)
	if f % 3000 == 0 then summary() end
	if f > (MAXF or 15000) then
		summary()
		um.stop(0)
	end
end)
