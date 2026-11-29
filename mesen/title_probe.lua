-- Umihara Kawase for the Casio Loopy
-- Copyright (C) 2026 Derek Quenneville
-- SPDX-License-Identifier: GPL-2.0-or-later
--
-- title_probe.lua: no input from power-on. Logs the title/demo state cells
-- (docs/wram.md) every 30 frames and takes screenshots, to check the
-- reading of 80:EBC6 (1500-frame timeout) and 80:88B2 (attract path).
-- Output: ref/title_probe.txt, screenshots/snes/title_probe/f<frame>.png

local SHOTS = { [60]=1, [180]=1, [300]=1, [600]=1, [900]=1, [1200]=1,
	[1500]=1, [1650]=1, [1800]=1, [2100]=1, [2400]=1, [3000]=1, [3600]=1 }

um.out("title_probe.txt", "frame  0200 0202 0204 025B 0270 0272 0274 1A00")
um.on_frame(function(f)
	if f % 30 == 0 then
		um.out("title_probe.txt", string.format("%5d  %02X   %04X %04X %02X   %04X %04X %04X %04X",
			f, um.r8(0x200), um.r16(0x202), um.r16(0x204), um.r8(0x25B),
			um.r16(0x270), um.r16(0x272), um.r16(0x274), um.r16(0x1A00)))
	end
	if SHOTS[f] then um.shot(string.format("snes/title_probe/f%05d.png", f)) end
	if f >= 3600 then um.stop(0) end
end)
