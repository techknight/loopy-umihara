-- Umihara Kawase for the Casio Loopy
-- Copyright (C) 2026 Derek Quenneville
-- SPDX-License-Identifier: GPL-2.0-or-later
--
-- demo_trace.lua: follow the attract demo from power-on with no input and
-- log, every frame while $0204 bit 8 (playback) is set: the pad word the
-- demo produced ($0240), the random state ($023E), the field ($025B) and
-- the playback cells ($0262/$0264/$0265). Checks tools/um_demo.py's
-- decode frame by frame (tools/demo_check.py) and records the random
-- state the demo starts from.
-- Output: ref/demo_trace.txt, screenshots/snes/demo_trace/*.png

local MAXF = STOP_FRAME or 3200
local was = false
local start = nil

um.out("demo_trace.txt", "# frame dframe 0240 023E 025B 0262 0264 0265 0202 0204")
um.on_frame(function(f)
	local p = (um.r16(0x204) & 0x0100) ~= 0
	if p and not was then
		start = f
		um.out("demo_trace.txt", string.format("# playback starts at frame %d", f))
		um.shot(string.format("snes/demo_trace/start_f%05d.png", f))
	end
	if p then
		local d = f - start
		um.out("demo_trace.txt", string.format("%d %d %04X %04X %02X %04X %02X %02X %04X %04X",
			f, d, um.r16(0x240), um.r16(0x23E), um.r8(0x25B), um.r16(0x262),
			um.r8(0x264), um.r8(0x265), um.r16(0x202), um.r16(0x204)))
		if d % 120 == 0 then
			um.shot(string.format("snes/demo_trace/d%05d.png", d))
		end
	end
	if was and not p then
		um.out("demo_trace.txt", string.format("# playback ends at frame %d", f))
		um.stop(0)
	end
	was = p
	if f >= MAXF then um.stop(0) end
end)
