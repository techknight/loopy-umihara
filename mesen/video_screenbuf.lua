-- Umihara Kawase for the Casio Loopy
-- Copyright (C) 2026 Derek Quenneville
-- SPDX-License-Identifier: GPL-2.0-or-later
--
-- video_screenbuf.lua: is emu.takeScreenshot() synchronous with the frame
-- the script logs, and does the V-IRQ brightness (80:8433, $0BC0 set by
-- 80:E64C/80:E66A) show below the water line? Natural attract demo (field
-- $27). For playback frames d = FROM..FROM+5 it writes the whole
-- emu.getScreenBuffer() (hex ARGB rows) and a screenshot, with the state the
-- frame was drawn with. Verification only (docs/methodology.md).
--
-- Output: ref/video/screenbuf/dNNNNN.txt ("# w h bright 0BC0 vtimer main
-- 0B8C..."; then one hex line per row), screenshots/video/screenbuf/dNNNNN.png

local FROM = FROM or 358
local was, start = false, nil

um.on_frame(function(f)
	local p = (um.r16(0x204) & 0x0100) ~= 0
	if p and not was then start = f end
	was = p
	if not p then
		if f > 6000 then um.stop(1) end
		return
	end
	local d = f - start
	if d >= FROM and d <= FROM + 5 then
		local s = emu.getState()
		local buf = emu.getScreenBuffer()
		local n = #buf
		local w = 256
		local h = n // w
		local path = string.format("video/screenbuf/d%05d.txt", d)
		um.out(path, string.format("# n=%d w=%d h=%d bright=%d w0BC0=%02X vtimer=%d main=%d w0212=%04X w0BB2=%04X t0B8C=%s",
			n, w, h, s["ppu.screenBrightness"], um.r8(0xBC0), s["internalRegisters.verticalTimer"],
			s["ppu.mainScreenLayers"], um.r16(0x212), um.r16(0xBB2), um.hex(0xB8C, 8)))
		for y = 0, h - 1 do
			local t = {}
			for x = 0, w - 1 do
				t[#t + 1] = string.format("%06X", buf[y * w + x + 1] & 0xFFFFFF)
			end
			um.out(path, table.concat(t))
		end
		um.shot(string.format("video/screenbuf/d%05d.png", d))
	end
	if d > FROM + 5 then um.stop(0) end
end)
