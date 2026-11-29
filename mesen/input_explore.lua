-- Umihara Kawase for the Casio Loopy
-- Copyright (C) 2026 Derek Quenneville
-- SPDX-License-Identifier: GPL-2.0-or-later
--
-- input_explore.lua: drive the original's pad from a schedule and take
-- screenshots, to learn the menu flow before writing input traces.
--   --define INPUT="420:1000,430:0,600:1000,610:0"   frame:SNESpadhex, held until the next
--   --define EVERY=30 --define STOP_FRAME=1500 --define TAG=explore1
-- Frames are counted at 80:80EA as the port counts them; the pad value for
-- frame F is set at the auto-joypad poll before the kernel reads it.
-- SNES pad word bits (as $4218 | $4219 << 8): $8000 B, $4000 Y, $2000 Select,
-- $1000 Start, $0800 Up, $0400 Down, $0200 Left, $0100 Right, $0080 A,
-- $0040 X, $0020 L, $0010 R.
-- Output: screenshots/snes/<TAG>/fNNNNN.png

local sched = {}
for f, v in string.gmatch(INPUT or "", "(%d+):(%x+)") do
	sched[#sched + 1] = { tonumber(f), tonumber(v, 16) }
end
table.sort(sched, function(a, b) return a[1] < b[1] end)
local tag = TAG or "explore"
local every = EVERY or 30
local MAXF = STOP_FRAME or 1500
local hooks = 0
local at_start = -1

local function pad_for(frame)
	local v = 0
	for _, e in ipairs(sched) do
		if e[1] <= frame then v = e[2] else break end
	end
	return v
end

local names = {
	{ 0x8000, "b" }, { 0x4000, "y" }, { 0x2000, "select" }, { 0x1000, "start" },
	{ 0x0800, "up" }, { 0x0400, "down" }, { 0x0200, "left" }, { 0x0100, "right" },
	{ 0x0080, "a" }, { 0x0040, "x" }, { 0x0020, "l" }, { 0x0010, "r" },
}

emu.addMemoryCallback(function()
	hooks = hooks + 1
end, emu.callbackType.exec, 0x8080EA, 0x8080EA, emu.cpuType.snes, emu.memType.snesMemory)

emu.addEventCallback(function()
	local v = pad_for(hooks + 1)
	local t = {}
	for _, n in ipairs(names) do t[n[2]] = (v & n[1]) ~= 0 end
	emu.setInput(t, 0)
end, emu.eventType.inputPolled)

emu.addEventCallback(function()
	at_start = hooks
end, emu.eventType.startFrame)

emu.addEventCallback(function()
	local f = at_start + 1
	if f > 0 and f % every == 0 then
		um.shot(string.format("snes/%s/f%05d.png", tag, f))
	end
	if hooks >= MAXF then um.stop(0) end
end, emu.eventType.endFrame)
