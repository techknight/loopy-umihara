-- Umihara Kawase for the Casio Loopy
-- Copyright (C) 2026 Derek Quenneville
-- SPDX-License-Identifier: GPL-2.0-or-later
--
-- menu5608_probe.lua: the replay menu's save-RAM list and $7E:5608 (docs/disasm.md
-- "Replay menu"). Save RAM is given one valid entry at frame 1 (signature 82:C308,
-- link list from $70:000A, word checksum 0 as 82:C1E5 checks it), then the menu is
-- reached from the title (Down, Start, as test/input/title_replay.txt), item 1
-- (play, 82:BA76) is taken, and row 1 of the 82:B7EC list is taken twice.
-- Pad forced at 80:8134. Logs every write of $7E:5608-5609 with its PC, the row-1
-- label chosen at 82:B75D, and the number column at 82:B7AA; screenshots of each step.
--   --define FIELD=n   the entry's field (default 3; 5 has record byte 4 = 10)
--   --define FW=v      bits ORed into its field word (default $4000, an exit)
-- Output: ref/<REF>/menu5608.txt, shots menu5608/*.png

local W = emu.memType.snesWorkRam
local BUS = emu.memType.snesMemory
local S = emu.memType.snesSaveRam
local OUT = "menu5608.txt"
local FIELD = FIELD or 3
local FW = FW or 0x4000 -- field word bits (OR FIELD)

local function w16(t, a, v) t[a] = v & 0xFF; t[a + 1] = (v >> 8) & 0xFF end

local function forge()
	local t = {}
	for i = 0, 0x7FF do t[i] = 0 end
	-- the 8-byte signature 82:C1E5 compares, read from the cartridge
	for i = 0, 7 do t[i] = emu.read(0x82C308 + i, BUS) end
	w16(t, 0x0A, 0x000C)           -- list head
	w16(t, 0x0C, 0x0000)           -- +0 link: last
	w16(t, 0x0E, 0x0012)           -- +2 length: 6 bytes copied + $0C
	local name = {0x54, 0x45, 0x53, 0x54, 0, 0, 0, 0}
	for i = 1, 8 do t[0x10 + i - 1] = name[i] end
	w16(t, 0x18, FW | FIELD)       -- +$0C field word
	w16(t, 0x1A, 0x00FF)           -- +$0E placeholder
	w16(t, 0x1C, 0x00FF)           -- +$10 end mark
	local sum = 0
	for a = 0, 0x7FE, 2 do sum = (sum + t[a] + (t[a + 1] << 8)) & 0xFFFF end
	w16(t, 0x08, (0x10000 - sum) & 0xFFFF)
	for i = 0, 0x7FF do emu.write(i, t[i], S) end
	um.out(OUT, string.format("forged save RAM: entry at $0C, field word %04X, checksum %04X",
		FW | FIELD, (0x10000 - sum) & 0xFFFF))
end

local at = nil
local sched = {}
local function press(rel, v, n)
	for i = 0, (n or 4) - 1 do sched[rel + i] = v end
end
-- relative to the frame the menu's set-up reaches 82:AC1B
press(80, 0x0400)   -- Down: cursor 0 -> 1 (play)
press(100, 0x0080)  -- A: take it
press(200, 0x0400)  -- Down: list row 0 -> 1
press(220, 0x0080)  -- A: row 1 (toggle)
press(320, 0x0080)  -- A: row 1 again
local shots = {[70] = "menu", [180] = "list_a", [300] = "list_b", [400] = "list_c"}

emu.addMemoryCallback(function()
	local f = um.frame + 1
	local v = 0
	if f >= 420 and f < 426 then v = 0x0400 end
	if f >= 440 and f < 446 then v = 0x1000 end
	if at and sched[f - at] then v = sched[f - at] end
	emu.write(0x240, v & 0xFF, W)
	emu.write(0x241, v >> 8, W)
	emu.write(0x242, 0, W)
	emu.write(0x243, 0, W)
end, emu.callbackType.exec, 0x808134, 0x808134, emu.cpuType.snes, BUS)

emu.addMemoryCallback(function()
	if not at then at = um.frame end
	um.out(OUT, string.format("%d menu set-up 82:AC1B", um.frame + 1))
end, emu.callbackType.exec, 0x82AC1B, 0x82AC1B, emu.cpuType.snes, BUS)

emu.addMemoryCallback(function(addr, value)
	local s = emu.getState()
	um.out(OUT, string.format("%d write %04X=%02X pc=%02X:%04X  5608=%04X", um.frame + 1, addr & 0xFFFF, value,
		s["cpu.k"], s["cpu.pc"], um.r16(0x5608)))
end, emu.callbackType.write, 0x7E5608, 0x7E5609, emu.cpuType.snes, BUS)

emu.addMemoryCallback(function()
	local s = emu.getState()
	um.out(OUT, string.format("%d 82:B75D row 1 label, 5608=%04X", um.frame + 1, um.r16(0x5608)))
end, emu.callbackType.exec, 0x82B75D, 0x82B75D, emu.cpuType.snes, BUS)

for _, pc in ipairs({0x82B763, 0x82B767}) do
	emu.addMemoryCallback(function()
		local s = emu.getState()
		um.out(OUT, string.format("%d %02X:%04X row 1 text %s", um.frame + 1, 0x82, pc & 0xFFFF,
			pc == 0x82B763 and "82:BE92" or "82:BEA2"))
	end, emu.callbackType.exec, pc, pc, emu.cpuType.snes, BUS)
end

emu.addMemoryCallback(function()
	local s = emu.getState()
	um.out(OUT, string.format("%d 82:B7AA number=%04X (82=%04X 84=%04X) 5608=%04X", um.frame + 1, s["cpu.a"],
		um.r16(0x82), um.r16(0x84), um.r16(0x5608)))
end, emu.callbackType.exec, 0x82B7AA, 0x82B7AA, emu.cpuType.snes, BUS)

um.on_frame(function(f)
	if f == 1 then forge() end
	if at and shots[f - at] then
		um.shot(string.format("menu5608/%s_%05d.png", shots[f - at], f))
	end
	if at and f > at + 410 then um.stop(0) end
	if f > 3000 then um.stop(1) end
end)
