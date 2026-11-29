-- Umihara Kawase for the Casio Loopy
-- Copyright (C) 2026 Derek Quenneville
-- SPDX-License-Identifier: GPL-2.0-or-later
--
-- video_sync.lua: frame-exact checks for docs/video-design.md, natural
-- attract demo (field $27). Verification only (docs/methodology.md).
--
-- 1. IRQ 80:8433: an exec hook on 80:8456 (STA $2100) logs the scanline and
--    H counter when the brightness $0BC0 is written, and the V-IRQ line
--    ($4209, written at 80:E681) that frame -> ref/video/sync/irq.txt
-- 2. NMI 80:83CD (STA $2102 with $0236 | $8000): the value written
--    -> ref/video/sync/oamaddr.txt
-- 3. Screenshot lag: "F" lines (mesen/video_frames.lua format) for playback
--    frames d = 350-370, VRAM/CGRAM dumps at d = 360, screenshots at
--    d = 354-366 -> ref/video/sync/frames.txt, vram_d360.txt, cgram_d360.txt,
--    screenshots/video/sync/dNNNNN.png. tools/video_layers.py renders d=360
--    and is compared with each screenshot.

local WRAM = emu.memType.snesWorkRam
local VRAM = emu.memType.snesVideoRam
local CGRAM = emu.memType.snesCgRam
local OAM = emu.memType.snesSpriteRam
local BUS = emu.memType.snesMemory
local D = "video/sync/"

local function hexrange(mem, a, n)
	local t = {}
	for i = 0, n - 1 do t[#t + 1] = string.format("%02X", emu.read(a + i, mem)) end
	return table.concat(t)
end

local was, start = false, nil
local function dnow()
	if start then return um.frame + 1 - start end
	return -1
end

emu.addMemoryCallback(function()
	local s = emu.getState()
	um.out(D .. "irq.txt", string.format("frame %d d %d scanline %d hcounter %d A=%02X w0BC0=%02X vtimer=%d w0212=%04X w0BB2=%04X",
		um.frame + 1, dnow(), s["ppu.scanline"], s["internalRegisters.hCounter"], s["cpu.a"] & 0xFF,
		um.r8(0xBC0), s["internalRegisters.verticalTimer"], um.r16(0x212), um.r16(0xBB2)))
end, emu.callbackType.exec, 0x808456, 0x808456, emu.cpuType.snes, BUS)

emu.addMemoryCallback(function()
	local s = emu.getState()
	if start and dnow() < 900 then
		um.out(D .. "oamaddr.txt", string.format("frame %d d %d A=%04X w027C=%04X w027E=%04X",
			um.frame + 1, dnow(), s["cpu.a"], um.r16(0x27C), um.r16(0x27E)))
	end
end, emu.callbackType.exec, 0x8083CD, 0x8083CD, emu.cpuType.snes, BUS)

um.out(D .. "frames.txt", "# F frame play d 0202 0204 025B 0210 0212 0BB2 0BC0 021E 0236 0220 0222 bright main sub vtimer oamBase oamPrio vw cw hdma(0B80-0BAD) oam(544)")
um.on_frame(function(f)
	local p = (um.r16(0x204) & 0x0100) ~= 0
	if p and not was then start = f end
	was = p
	if not p then
		if f > 6000 then um.stop(1) end
		return
	end
	local d = f - start
	local s = emu.getState()
	if d >= 350 and d <= 370 then
		-- trailing fields: the PPU's BG1 H and V scroll registers at the end of
		-- the frame (the values the frame was drawn with; $210E = $0212 - 1)
		um.out(D .. "frames.txt", string.format("F %d 1 %d %04X %04X %02X %04X %04X %04X %02X %04X %04X %04X %04X %d %d %d %d %d %s 0 0 %s %s %d %d",
			f, d, um.r16(0x202), um.r16(0x204), um.r8(0x25B), um.r16(0x210), um.r16(0x212),
			um.r16(0xBB2), um.r8(0xBC0), um.r16(0x21E), um.r16(0x236), um.r16(0x220), um.r16(0x222),
			s["ppu.screenBrightness"], s["ppu.mainScreenLayers"], s["ppu.subScreenLayers"],
			s["internalRegisters.verticalTimer"], s["ppu.oamBaseAddress"], tostring(s["ppu.enableOamPriority"]),
			hexrange(WRAM, 0x0B80, 0x2E), hexrange(OAM, 0, 544),
			s["ppu.layers[0].hscroll"], s["ppu.layers[0].vscroll"]))
	end
	if d == 360 then
		for a = 0, 0xFFFF, 64 do
			um.out(D .. "vram_d360.txt", string.format("%04X %s", a, hexrange(VRAM, a, 64)))
		end
		for a = 0, 0x1FF, 64 do
			um.out(D .. "cgram_d360.txt", string.format("%03X %s", a, hexrange(CGRAM, a, 64)))
		end
	end
	if d >= 354 and d <= 366 then
		um.shot(string.format("video/sync/d%05d.png", d))
	end
	if d >= 900 then um.stop(0) end
end)
