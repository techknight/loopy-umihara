-- Umihara Kawase for the Casio Loopy
-- Copyright (C) 2026 Derek Quenneville
-- SPDX-License-Identifier: GPL-2.0-or-later
--
-- ending_probe.lua: verification for docs/disasm.md (IRQ during the ending).
-- Start a game at frame 420, force an exit after 120 field frames and make
-- the exit lead to field $26 (record bytes $21-$24 = $FF), so the ending
-- 80:8618 runs. Logs, for sampled frames, the scanline and $0BC0 at the
-- IRQ's $2100 write (80:8456) and the $4200/$2100 state; screenshots.
-- Output: <ref>/ending.txt, <shots>/re-disasm/end_fNNNNN.png
local W = emu.memType.snesWorkRam
local OUT = "ending.txt"
local frame = 0
local function log(t) um.out(OUT, string.format("f%05d %s", frame, t)) end
local pads = { { 420, 425, 0x1000 } }
emu.addMemoryCallback(function()
	local v = 0
	for _, p in ipairs(pads) do
		if frame + 1 >= p[1] and frame + 1 <= p[2] then v = v | p[3] end
	end
	emu.write(0x240, v & 0xFF, W)
	emu.write(0x241, v >> 8, W)
	emu.write(0x242, 0, W)
	emu.write(0x243, 0, W)
end, emu.callbackType.exec, 0x808134, 0x808134)

local force_exit_at = -1
local ending_at = -1
emu.addMemoryCallback(function()
	if force_exit_at < 0 then force_exit_at = frame + 120 end
	log("field loop start")
end, emu.callbackType.exec, 0x808778, 0x808778)
emu.addMemoryCallback(function()
	if force_exit_at >= 0 and frame >= force_exit_at then
		force_exit_at = 1e9
		local v = um.r16(0x202) | 0xC000
		emu.write(0x202, v & 0xFF, W)
		emu.write(0x203, v >> 8, W)
		log("forced $0202 |= C000")
	end
end, emu.callbackType.exec, 0x8087D6, 0x8087D6)
emu.addMemoryCallback(function()
	emu.write(0x025B, 0x26, W)
	emu.write(0x043B, 0x00, W)
	log("exit: forced $025B=26")
end, emu.callbackType.exec, 0x8085C2, 0x8085C2)
emu.addMemoryCallback(function()
	ending_at = frame
	log("ending 80:8618")
end, emu.callbackType.exec, 0x808618, 0x808618)
emu.addMemoryCallback(function()
	log(string.format("82:CFE0 ($0272 reached 0), $0BB2=%04X $0BC0=%02X $0202=%04X",
		um.r16(0xBB2), um.r8(0xBC0), um.r16(0x202)))
end, emu.callbackType.exec, 0x82CFE0, 0x82CFE0)

local irq_this = {}
local irq_frames = {}
emu.addMemoryCallback(function()
	if ending_at < 0 then return end
	local rel = frame - ending_at
	if rel % 50 == 0 or (rel > 230 and rel < 250) then
		if not irq_this[frame] then
			irq_this[frame] = true
			local s = emu.getState()
			log(string.format("IRQ $2100<-%02X scanline %d hclock %s (ending+%d)", um.r8(0xBC0),
				s["ppu.scanline"], tostring(s["ppu.hClock"]), rel))
		end
	end
	irq_frames[frame] = true
end, emu.callbackType.exec, 0x808456, 0x808456)

um.on_frame(function(f)
	frame = f
	if ending_at >= 0 then
		local rel = f - ending_at
		if rel == 100 or rel == 1000 or rel == 3000 then
			um.shot(string.format("re-disasm/end_f%05d.png", f))
		end
		if rel > 0 and rel % 500 == 0 then
			local n = 0
			for g = f - 499, f do if irq_frames[g] then n = n + 1 end end
			log(string.format("IRQ fired in %d of the last 500 frames", n))
		end
		if rel >= 3100 then um.stop(0) end
	end
	if f >= 8000 then um.stop(1) end
end)
