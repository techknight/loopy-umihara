-- Umihara Kawase for the Casio Loopy
-- Copyright (C) 2026 Derek Quenneville
-- SPDX-License-Identifier: GPL-2.0-or-later
--
-- input_probe.lua: which button does the title menu take? Scheduled pad
-- values are put into the game at its own pad read rather than through
-- Mesen's controller input (which did not reach the game in test-runner
-- mode): at 80:8134, just before the kernel copies $0240 to $024C, $0240 is
-- set to the value the kernel computes at 80:80FB-810C from a raw $4218/
-- $4219 word -- the raw bits with $FFF0, plus Y ($4000) copied to A ($0080)
-- and X ($0040) to B ($8000); $4016 bit 0 reads 0 here (verified earlier:
-- $0240 bit 0 stays clear without input).
-- Presses Start at 420, A at 500, B at 580 (6 frames each); logs per hook
-- frame 410-620 the pad cells; screenshots after each press.
-- Output: ref/input_probe.txt, screenshots/snes/input_probe/fNNNNN.png

local sched = { {420, 0x1000}, {426, 0}, {500, 0x0080}, {506, 0}, {580, 0x8000}, {586, 0} }
local hooks = 0
local at_start = -1

local function pad_for(frame)
	local v = 0
	for _, e in ipairs(sched) do
		if e[1] <= frame then v = e[2] else break end
	end
	return v
end

local function merged(raw)
	return (raw & 0xFFF0) | (((raw >> 8) & 0x40) << 1) | ((raw & 0x40) << 9)
end

emu.addMemoryCallback(function()
	hooks = hooks + 1
	if hooks >= 410 and hooks <= 620 then
		um.out("input_probe.txt", string.format("hook %d 0240=%04X 0244=%04X", hooks, um.r16(0x240), um.r16(0x244)))
	end
	if hooks >= 640 then um.stop(0) end
end, emu.callbackType.exec, 0x8080EA, 0x8080EA, emu.cpuType.snes, emu.memType.snesMemory)

-- 80:8134 LDA $0240: the pass after hook h reads the pad for frame h + 1.
emu.addMemoryCallback(function()
	local v = merged(pad_for(hooks + 1))
	emu.write(0x240, v & 0xFF, emu.memType.snesWorkRam)
	emu.write(0x241, v >> 8, emu.memType.snesWorkRam)
end, emu.callbackType.exec, 0x808134, 0x808134, emu.cpuType.snes, emu.memType.snesMemory)

emu.addEventCallback(function()
	at_start = hooks
end, emu.eventType.startFrame)

emu.addEventCallback(function()
	local f = at_start + 1
	if f == 440 or f == 470 or f == 520 or f == 550 or f == 600 or f == 630 then
		um.shot(string.format("snes/input_probe/f%05d.png", f))
	end
end, emu.eventType.endFrame)
