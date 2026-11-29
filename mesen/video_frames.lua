-- Umihara Kawase for the Casio Loopy
-- Copyright (C) 2026 Derek Quenneville
-- SPDX-License-Identifier: GPL-2.0-or-later
--
-- video_frames.lua: per-frame PPU use of the original during the title and an
-- attract demo, for docs/video-design.md. Verification tooling only: every
-- number it produces checks a reading of the ROM's code
-- (docs/methodology.md).
--
-- Defines: DEMO=n (0-2) forces built-in demo n by the seed trick of
--          mesen/demo_force.lua (82:AAAA); without it the natural demo
--          (field $27) runs. TAG names the output (default "natural" or
--          "demoN").
--
-- Output (ref/video/<tag>/):
--   frames.txt  one "F" line per frame at endFrame (the picture just drawn):
--               frame, WRAM $0202 $0204 $025B $0210 $0212 $0BB2 $0BC0 $021E
--               $0236 $0220 $0222, PPU brightness, main/sub screen layers,
--               V-IRQ line, OAM priority rotation state, the HDMA tables
--               $0B80-$0BAD, VRAM/CGRAM bytes written through $2118/$2119 and
--               $2122 during the frame (write callbacks), and the 544 OAM
--               bytes.
--   nmi.txt     one "N" line per uploading NMI (80:81C6, after the $0201
--               bit 7 test at 80:81B8): the VRAM queue at $0280 (80:83EC,
--               7-byte entries), the $0226/$0228/$022A/$022C request words
--               (80:81EC-82DD), $0220/$0222 (80:82E0-833D), $0201 bit 4
--               (80:8340-837B) and the CGRAM request $0238/$023A (80:837E).
--   vram_dN.txt / cgram_dN.txt  VRAM and CGRAM at playback frames d=100,
--               400, 700.
-- Screenshots (screenshots/video/<tag>/): title/pre-play every 150 frames,
-- playback pairs (d, d+1) every 120 frames.

local WRAM = emu.memType.snesWorkRam
local VRAM = emu.memType.snesVideoRam
local CGRAM = emu.memType.snesCgRam
local OAM = emu.memType.snesSpriteRam
local BUS = emu.memType.snesMemory

local want = DEMO
local TAG = TAG or (want and string.format("demo%d", want) or "natural")
local D = "video/" .. TAG .. "/"

local function hexrange(mem, a, n)
	local t = {}
	for i = 0, n - 1 do t[#t + 1] = string.format("%02X", emu.read(a + i, mem)) end
	return table.concat(t)
end

-- demo selection, as mesen/demo_force.lua
local function rng(s)
	local c
	local a = s + 0x8765
	c = (a >> 16) & 1; a = a & 0xFFFF
	local nc = (a >> 15) & 1; a = ((a << 1) | c) & 0xFFFF; c = nc
	a = ((a >> 8) | (a << 8)) & 0xFFFF
	a = a ~ 0xBCDE
	nc = a & 1; a = (a >> 1) | (c << 15); c = nc
	nc = a & 1; a = (a >> 1) | (c << 15); c = nc
	a = a + 0x1969 + c; c = (a >> 16) & 1; a = a & 0xFFFF
	nc = a & 1; a = (a >> 1) | (c << 15); c = nc
	a = a + s + c; a = a & 0xFFFF
	return a
end

if want then
	emu.addMemoryCallback(function()
		local div = um.r16(0x272) + 3
		if div >= 0x100 then div = 0xFF end
		local s = um.r16(0x23E)
		for i = 0, 0xFFFF do
			local t = (s + i) & 0xFFFF
			local r = rng(t)
			local dividend = ((r >> 8) | (r << 8)) & 0xFFFF
			if dividend % div == want then
				emu.write(0x23E, t & 0xFF, WRAM)
				emu.write(0x23F, t >> 8, WRAM)
				return
			end
		end
	end, emu.callbackType.exec, 0x82AAAA, 0x82AAAA, emu.cpuType.snes, BUS)
end

-- bytes written to the PPU memory ports this frame
local vw, cw = 0, 0
emu.addMemoryCallback(function() vw = vw + 1 end, emu.callbackType.write, 0x2118, 0x2119, emu.cpuType.snes, BUS)
emu.addMemoryCallback(function() cw = cw + 1 end, emu.callbackType.write, 0x2122, 0x2122, emu.cpuType.snes, BUS)

-- NMI upload requests, read before 80:81C6 performs them
emu.addMemoryCallback(function()
	local q = {}
	local x = 0x280
	local total = 0
	for _ = 1, 16 do
		local size = um.r16(x)
		if size == 0 then break end
		local addr = um.r16(x + 2)
		local src = um.r16(x + 4) | (um.r8(x + 6) << 16)
		q[#q + 1] = string.format("%04X:%04X:%06X", size, addr, src)
		total = total + size
		x = x + 7
	end
	um.out(D .. "nmi.txt", string.format("N %d q=%d [%s] 226=%04X 228=%04X 22A=%04X 22C=%04X 220=%04X 222=%04X 201=%02X 238=%04X 23A=%04X",
		um.frame + 1, total, table.concat(q, " "), um.r16(0x226), um.r16(0x228), um.r16(0x22A), um.r16(0x22C),
		um.r16(0x220), um.r16(0x222), um.r8(0x201), um.r16(0x238), um.r16(0x23A)))
end, emu.callbackType.exec, 0x8081C6, 0x8081C6, emu.cpuType.snes, BUS)

local MAXF = STOP_FRAME or 9000
local was = false
local start = nil
local after_end = nil

um.out(D .. "frames.txt", "# F frame play d 0202 0204 025B 0210 0212 0BB2 0BC0 021E 0236 0220 0222 bright main sub vtimer oamBase oamPrio vw cw hdma(0B80-0BAD) oam(544)")

um.on_frame(function(f)
	local s = emu.getState()
	local p = (um.r16(0x204) & 0x0100) ~= 0
	if p and not was then start = f end
	local d = p and (f - start) or -1
	local hd = hexrange(WRAM, 0x0B80, 0x2E)
	um.out(D .. "frames.txt", string.format("F %d %d %d %04X %04X %02X %04X %04X %04X %02X %04X %04X %04X %04X %d %d %d %d %d %s %d %d %s %s",
		f, p and 1 or 0, d, um.r16(0x202), um.r16(0x204), um.r8(0x25B), um.r16(0x210), um.r16(0x212),
		um.r16(0xBB2), um.r8(0xBC0), um.r16(0x21E), um.r16(0x236), um.r16(0x220), um.r16(0x222),
		s["ppu.screenBrightness"], s["ppu.mainScreenLayers"], s["ppu.subScreenLayers"],
		s["internalRegisters.verticalTimer"], s["ppu.oamBaseAddress"], tostring(s["ppu.enableOamPriority"]),
		vw, cw, hd, hexrange(OAM, 0, 544)))
	vw, cw = 0, 0
	if not p and f % 150 == 0 then
		um.shot(string.format("video/%s/f%05d.png", TAG, f))
	end
	if p then
		if d % 120 == 0 or d % 120 == 1 then
			um.shot(string.format("video/%s/d%05d.png", TAG, d))
		end
		if d == 100 or d == 400 or d == 700 then
			for a = 0, 0xFFFF, 64 do
				um.out(string.format("%svram_d%d.txt", D, d), string.format("%04X %s", a, hexrange(VRAM, a, 64)))
			end
			for a = 0, 0x1FF, 64 do
				um.out(string.format("%scgram_d%d.txt", D, d), string.format("%03X %s", a, hexrange(CGRAM, a, 64)))
			end
		end
	end
	if was and not p then after_end = f end
	was = p
	if (after_end and f >= after_end + 30) or f >= MAXF then um.stop(0) end
end)
