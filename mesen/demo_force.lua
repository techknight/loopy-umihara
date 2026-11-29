-- Umihara Kawase for the Casio Loopy
-- Copyright (C) 2026 Derek Quenneville
-- SPDX-License-Identifier: GPL-2.0-or-later
--
-- demo_force.lua: make the attract selection (82:AA9A) pick built-in demo
-- DEMO (0-2, set with --define DEMO=n) and trace its playback like
-- demo_trace.lua. Verification of tools/um_demo.py only.
--
-- Just before 82:AAAA (JSL 81:D361) the random state $023E is replaced by a
-- seed whose next draw, byte-swapped and divided by min($0272+3, 255),
-- leaves remainder DEMO (82:AAAE-AAD5). The draw is 81:D361 reproduced
-- below, carries included.
-- Output: ref/demo_trace_<n>.txt, screenshots/snes/demo_force_<n>/*.png

local want = DEMO or 0
local OUTF = string.format("demo_trace_%d.txt", want)

local function rng(s)
	local c
	local a = s + 0x8765
	c = (a >> 16) & 1; a = a & 0xFFFF                          -- CLC; ADC #$8765
	local nc = (a >> 15) & 1; a = ((a << 1) | c) & 0xFFFF; c = nc  -- ROL
	a = ((a >> 8) | (a << 8)) & 0xFFFF                          -- XBA
	a = a ~ 0xBCDE                                              -- EOR #$BCDE
	nc = a & 1; a = (a >> 1) | (c << 15); c = nc                -- ROR
	nc = a & 1; a = (a >> 1) | (c << 15); c = nc                -- ROR
	a = a + 0x1969 + c; c = (a >> 16) & 1; a = a & 0xFFFF       -- ADC #$1969
	nc = a & 1; a = (a >> 1) | (c << 15); c = nc                -- ROR
	a = a + s + c; a = a & 0xFFFF                               -- ADC $023E
	return a
end

emu.addMemoryCallback(function()
	local div = um.r16(0x272) + 3
	if div >= 0x100 then div = 0xFF end
	local s = um.r16(0x23E)
	for i = 0, 0xFFFF do
		local t = (s + i) & 0xFFFF
		local r = rng(t)
		local dividend = ((r >> 8) | (r << 8)) & 0xFFFF
		if dividend % div == want then
			emu.write(0x23E, t & 0xFF, emu.memType.snesWorkRam)
			emu.write(0x23F, t >> 8, emu.memType.snesWorkRam)
			um.out(OUTF, string.format("# forced $023E=%04X (draw %04X, divisor %d, remainder %d) at frame %d",
				t, r, div, want, um.frame))
			return
		end
	end
	um.out(OUTF, "# no seed found")
end, emu.callbackType.exec, 0x82AAAA, 0x82AAAA, emu.cpuType.snes, emu.memType.snesMemory)

local MAXF = STOP_FRAME or 12000
local was = false
local start = nil
um.out(OUTF, "# frame dframe 0240 023E 025B 0262 0264 0265 0202 0204")
um.on_frame(function(f)
	local p = (um.r16(0x204) & 0x0100) ~= 0
	if p and not was then
		start = f
		um.out(OUTF, string.format("# playback starts at frame %d", f))
	end
	if p then
		local d = f - start
		um.out(OUTF, string.format("%d %d %04X %04X %02X %04X %02X %02X %04X %04X",
			f, d, um.r16(0x240), um.r16(0x23E), um.r8(0x25B), um.r16(0x262),
			um.r8(0x264), um.r8(0x265), um.r16(0x202), um.r16(0x204)))
		if d % 240 == 0 then
			um.shot(string.format("snes/demo_force_%d/d%05d.png", want, d))
		end
	end
	if was and not p then
		um.out(OUTF, string.format("# playback ends at frame %d", f))
		um.stop(0)
	end
	was = p
	if f >= MAXF then um.stop(0) end
end)
