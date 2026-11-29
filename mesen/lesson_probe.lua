-- Umihara Kawase for the Casio Loopy
-- Copyright (C) 2026 Derek Quenneville
-- SPDX-License-Identifier: GPL-2.0-or-later
--
-- lesson_probe.lua: verification of readings made from the ROM for
-- docs/fields.md (spawn groups, the pre-play lesson) and docs/gfx.md (the
-- BG1 row queue).
--
-- Start is pressed at the title (frames 420-425), so a new game starts on
-- field 0 through the play pass 80:855A, which calls 82:CAA4.
-- Defines:
--   FIELD=n     write $025B = n when 82:CAA4 is entered (picks the 82:CD95
--               entry; the rest of the pass still belongs to field 0)
--   PLAY=n      frames to keep running after the lesson ends (default 400)
--   TAG=name    output name
-- Hooks (addresses from build/gfx.lst):
--   82:CAC0 table match; 82:CD13 end of a lesson frame; 82:CD18 lesson end;
--   82:C930 label drawn (82:C7E3); 80:B410 BG1 row queued (X = VRAM word,
--   A = source offset in $7E); 81:CC1F spawn test (A = wave + $04C0);
--   81:CC4F spawn made; 81:9C2F actor removed (X = 2 * (slot - 1)).

local W = emu.memType.snesWorkRam
local BUS = emu.memType.snesMemory
local tagn = TAG or "lesson"
local OUT = tagn .. ".txt"
local PLAYN = PLAY or 400

local function r16(a) return emu.read(a, W) | (emu.read(a + 1, W) << 8) end
local function out(s) um.out(OUT, string.format("%6d ", um.frame + 1) .. s) end

-- pad: forced at 80:8134 (as mesen/wram_trace.lua does)
emu.addMemoryCallback(function()
	local f = um.frame + 1
	local v = 0
	if f >= 420 and f < 426 and not NOSTART then v = 0x1000 end
	emu.write(0x240, v & 0xFF, W)
	emu.write(0x241, v >> 8, W)
	emu.write(0x242, 0, W)
	emu.write(0x243, 0, W)
end, emu.callbackType.exec, 0x808134, 0x808134, emu.cpuType.snes, BUS)

-- FIELDPLAY=n: the whole play pass (80:855A) uses field n
emu.addMemoryCallback(function()
	if FIELDPLAY then emu.write(0x25B, FIELDPLAY, W) end
end, emu.callbackType.exec, 0x80855A, 0x80855A, emu.cpuType.snes, BUS)

emu.addMemoryCallback(function()
	if FIELD then emu.write(0x25B, FIELD, W) end
	out(string.format("CAA4 field %02X", emu.read(0x25B, W)))
end, emu.callbackType.exec, 0x82CAA4, 0x82CAA4, emu.cpuType.snes, BUS)

local lesson_n = 0
local lesson_end = nil
emu.addMemoryCallback(function()
	local s = emu.getState()
	out(string.format("CAC0 match X=%04X field %02X", s["cpu.x"], emu.read(0x25B, W)))
end, emu.callbackType.exec, 0x82CAC0, 0x82CAC0, emu.cpuType.snes, BUS)

emu.addMemoryCallback(function()
	lesson_n = lesson_n + 1
	out(string.format("L %4d 0250=%04X 0240=%04X 0400=%04X 0404=%04X 0406=%04X 040C=%04X 040E=%04X 0608=%04X 0600=%04X 0210=%04X 0212=%04X",
		lesson_n, r16(0x250), r16(0x240), r16(0x400), r16(0x404), r16(0x406),
		r16(0x40C), r16(0x40E), r16(0x608), r16(0x600), r16(0x210), r16(0x212)))
	if lesson_n % 30 == 1 then
		um.shot(string.format("%s/l%04d.png", tagn, lesson_n))
	end
end, emu.callbackType.exec, 0x82CD13, 0x82CD13, emu.cpuType.snes, BUS)

emu.addMemoryCallback(function()
	lesson_end = um.frame
	out(string.format("CD18 lesson end after %d frames, 0250=%04X", lesson_n, r16(0x250)))
end, emu.callbackType.exec, 0x82CD18, 0x82CD18, emu.cpuType.snes, BUS)

local label_shots = 0
local label_at = nil
emu.addMemoryCallback(function()
	out(string.format("C930 label drawn 0250=%04X", r16(0x250)))
	if label_shots < 2 then label_at = um.frame + 3 end
end, emu.callbackType.exec, 0x82C930, 0x82C930, emu.cpuType.snes, BUS)

emu.addMemoryCallback(function()
	local s = emu.getState()
	out(string.format("ROWQ 0212=%04X old=%04X X=%04X A=%04X", r16(0x212), r16(0x8E), s["cpu.x"], s["cpu.a"]))
end, emu.callbackType.exec, 0x80B410, 0x80B410, emu.cpuType.snes, BUS)

emu.addMemoryCallback(function()
	local s = emu.getState()
	local x = r16(0x90)
	out(string.format("SPT grp %d A=%04X 04C0=%04X 04B0=%04X 04A8=%04X", x // 2, s["cpu.a"], r16(0x4C0), r16(0x4B0 + x), r16(0x4A8 + x)))
end, emu.callbackType.exec, 0x81CC1F, 0x81CC1F, emu.cpuType.snes, BUS)

emu.addMemoryCallback(function()
	local x = r16(0x90)
	out(string.format("SPAWN grp %d 04C0=%04X 04A8=%04X slotcount=%04X", x // 2, r16(0x4C0), r16(0x4A8 + x), r16(0x26B)))
end, emu.callbackType.exec, 0x81CC4F, 0x81CC4F, emu.cpuType.snes, BUS)

emu.addMemoryCallback(function()
	local s = emu.getState()
	local x = s["cpu.x"]
	out(string.format("REMOVE slot %d 04C0=%04X 04A8=%04X", x // 2 + 1, r16(0x4C0), r16(0x4A8 + x)))
end, emu.callbackType.exec, 0x819C2F, 0x819C2F, emu.cpuType.snes, BUS)

um.on_frame(function(f)
	if f % 300 == 0 then
		out(string.format("F 04A0=%s 04C0=%04X 025B=%02X 0202=%04X", um.hex(0x4A0, 8), r16(0x4C0), emu.read(0x25B, W), r16(0x202)))
	end
	if label_at and f == label_at then
		label_shots = label_shots + 1
		um.shot(string.format("%s/label%d_f%05d.png", tagn, label_shots, f))
		label_at = nil
	end
	if lesson_end and f > lesson_end + PLAYN then
		out("stop")
		um.stop(0)
	end
	if f > (MAXF or 20000) then um.stop(1) end
end)
