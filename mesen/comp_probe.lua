-- Umihara Kawase for the Casio Loopy
-- Copyright (C) 2026 Derek Quenneville
-- SPDX-License-Identifier: GPL-2.0-or-later
--
-- comp_probe.lua: verification dumps for docs/gfx.md and docs/fields.md.
--
-- Power-on with no input; the attract demo loads field $27 near frame 1980
-- (docs/disasm.md). Hooks, all at addresses read from the listing:
--   80:8F34  decompressor entry: source $80-$82          -> "S <src>"
--   80:8F41  STX $90: X = first output offset
--   80:8F88 / 80:8FFF  before the callback JML [$83]: dump the segment
--            [base, $90) of $7E                           -> "G <base> <hex>"
--   80:8F92 / 80:9009  after the callback: base = $90
--   80:901E  end of stream: last segment, source end Y   -> "E <src> <y>"
--   80:88BB  after the demo stores the field in $025B: optionally replaced
--            by the field under test (FIELDS=all)
--   80:8757  end of the field set-up in 80:86FC (after 80:AF87, 80:B1EB,
--            80:E3A9, 80:8A81): dump WRAM $2000-$57FF
-- Frames LOAD+60/+120/+240 (and every 30 frames in natural mode): screenshot
-- plus PPU/scroll state; VRAM and CGRAM dumped at the first of them.
--
-- Defines: FIELDS=all  -> every distinct field record in turn, via emu.reset
--          (default: natural demo, field $27, shots until frame 3000)
-- Output: ref/gfx/comp_segments.txt, ref/gfx/fXX_*.txt,
--         screenshots/gfx/fXX_*.png
-- Verification only: values for the port come from the ROM (methodology.md).

local WRAM = emu.memType.snesWorkRam
local VRAM = emu.memType.snesVideoRam
local CGRAM = emu.memType.snesCgRam
local BUS = emu.memType.snesMemory

local function hexrange(mem, a, n)
	local t = {}
	for i = 0, n - 1 do t[#t + 1] = string.format("%02X", emu.read(a + i, mem)) end
	return table.concat(t)
end

-- field ids with a distinct record (pointer table 81:F218, 80:9093)
local ids = {}
do
	local seen = {}
	for i = 0, 63 do
		local p = emu.read(0x81F218 + 2 * i, BUS) | (emu.read(0x81F219 + 2 * i, BUS) << 8)
		if not seen[p] then seen[p] = true; ids[#ids + 1] = i end
	end
end

local ALL = (FIELDS == "all")
local idx = START or 1   -- START=n resumes at the n-th distinct record
local cur = ALL and ids[idx] or 0x27
local base = nil
local src = nil
local loaded = nil   -- frame of 80:8757
local armed = 0      -- frame the field was forced
local shots_done = 0

local function tag() return string.format("gfx/f%02X", cur) end

emu.addMemoryCallback(function()
	src = um.r8(0x82) << 16 | um.r16(0x80)
	um.out("gfx/comp_segments.txt", string.format("S %06X field %02X", src, cur))
end, emu.callbackType.exec, 0x808F34)

emu.addMemoryCallback(function()
	base = emu.getState()["cpu.x"]
end, emu.callbackType.exec, 0x808F41)

local function seg()
	local e = um.r16(0x90)
	local n = (e - base) & 0xFFFF
	um.out("gfx/comp_segments.txt", string.format("G %04X %s", base, hexrange(WRAM, base, n)))
end
emu.addMemoryCallback(seg, emu.callbackType.exec, 0x808F88)
emu.addMemoryCallback(seg, emu.callbackType.exec, 0x808FFF)
local function rebase() base = um.r16(0x90) end
emu.addMemoryCallback(rebase, emu.callbackType.exec, 0x808F92)
emu.addMemoryCallback(rebase, emu.callbackType.exec, 0x809009)
emu.addMemoryCallback(function()
	seg()
	um.out("gfx/comp_segments.txt", string.format("E %06X %04X", src, emu.getState()["cpu.y"]))
end, emu.callbackType.exec, 0x80901E)

emu.addMemoryCallback(function()
	if ALL then
		emu.write(0x025B, cur, WRAM)
	end
	armed = um.frame
end, emu.callbackType.exec, 0x8088BB)

emu.addMemoryCallback(function()
	loaded = um.frame
	local t = tag()
	um.out(t .. "_wram.txt", string.format("# field %02X WRAM $2000-$57FF at 80:8757, frame %d", cur, um.frame))
	for a = 0x2000, 0x57FF, 64 do
		um.out(t .. "_wram.txt", string.format("%04X %s", a, hexrange(WRAM, a, 64)))
	end
end, emu.callbackType.exec, 0x808757)

local function state_line(label)
	local s = emu.getState()
	local t = {label, string.format("frame=%d", um.frame)}
	for _, k in ipairs({"ppu.bgMode", "ppu.mode1Bg3Priority", "ppu.mainScreenLayers",
		"ppu.subScreenLayers", "ppu.colorMathEnabled", "ppu.colorMathAddSubscreen",
		"ppu.colorMathSubtractMode", "ppu.colorMathHalveResult", "ppu.fixedColor",
		"ppu.screenBrightness", "ppu.forcedBlank"}) do
		t[#t + 1] = k .. "=" .. tostring(s[k])
	end
	for l = 0, 3 do
		for _, f in ipairs({"tilemapAddress", "chrAddress", "doubleWidth", "doubleHeight", "hscroll", "vscroll"}) do
			local k = string.format("ppu.layers[%d].%s", l, f)
			t[#t + 1] = k .. "=" .. tostring(s[k])
		end
	end
	t[#t + 1] = string.format("w0210=%04X w0212=%04X w0202=%04X w021C=%02X w0BB2=%04X w022E=%04X w0230=%04X",
		um.r16(0x210), um.r16(0x212), um.r16(0x202), um.r8(0x21C), um.r16(0xBB2), um.r16(0x22E), um.r16(0x230))
	return table.concat(t, " ")
end

local function next_field()
	idx = idx + 1
	if idx > #ids then um.stop(0) return end
	cur = ids[idx]
	loaded = nil
	armed = 0
	shots_done = 0
	emu.reset()
end

um.on_frame(function(f)
	if loaded then
		local d = f - loaded
		local want = (d == 60 or d == 120 or d == 240) or ((not ALL) and d > 0 and d % 30 == 0)
		if want then
			local t = tag()
			um.out(t .. "_state.txt", state_line(string.format("shot d=%d", d)))
			um.shot(string.format("gfx/f%02X_d%04d.png", cur, d))
			if shots_done == 0 then
				for a = 0, 0xFFFF, 64 do
					um.out(t .. "_vram.txt", string.format("%04X %s", a, hexrange(VRAM, a, 64)))
				end
				for a = 0, 0x1FF, 64 do
					um.out(t .. "_cgram.txt", string.format("%03X %s", a, hexrange(CGRAM, a, 64)))
				end
				local hd = {}
				for a = 0x0B80, 0x0BC7 do hd[#hd + 1] = string.format("%02X", um.r8(a)) end
				um.out(t .. "_state.txt", "w0B80-0BC7 " .. table.concat(hd))
			end
			shots_done = shots_done + 1
		end
		if ALL and d >= 240 then next_field() return end
		if (not ALL) and f >= 3000 then um.stop(0) end
	elseif ALL and armed > 0 and f - armed > 900 then
		um.out("gfx/comp_segments.txt", string.format("# field %02X: no load done within 900 frames", cur))
		next_field()
	end
	if f > 400000 then um.stop(2) end
end)
