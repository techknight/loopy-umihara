-- Umihara Kawase for the Casio Loopy
-- Copyright (C) 2026 Derek Quenneville
-- SPDX-License-Identifier: GPL-2.0-or-later
--
-- exec_census.lua: count 65816 instructions executed per frame and record
-- every ROM address executed, from power-on to STOP_FRAME (default 3000:
-- title, then attract demo 2's gameplay).
--
-- Answers two design questions (docs/port-design.md): how much code a
-- frame runs (cost of a mechanical translation on the SH-1), and which
-- code runs at all (coverage for tools/dis65816.py entries).
-- Output: ref/exec_frames.txt (frame, instructions, playback flag),
--         ref/exec_pcs.txt (executed address ranges, bank-normalised)

local MAXF = STOP_FRAME or 3000
local count = 0
local seen = {}

-- The kernel's waits for the next NMI (80:80ED-80F0) and for auto-joypad
-- read (80:80F4-80F7) spin until the frame is over; they are the idle
-- time, not work, and are left out of the count (but kept in coverage).
local function hit(addr)
	local a = addr & 0x7FFFFF
	if not seen[a] then
		-- First time here: keep the M/X widths the instruction ran with
		-- (cpu.ps bits 5 and 4), for tools/entries_from_exec.py.
		local st = emu.getState()
		local ps = st["cpu.ps"]
		um.out("exec_mx.txt", string.format("%06X %d%d %s", a,
			(ps >> 5) & 1, (ps >> 4) & 1, st["cpu.emulationMode"] and "e" or "n"))
	end
	seen[a] = true
	if (a >= 0x0080ED and a <= 0x0080F0) or (a >= 0x0080F4 and a <= 0x0080F7) then
		return
	end
	count = count + 1
end

emu.addMemoryCallback(function(addr) hit(addr) end, emu.callbackType.exec,
	0x008000, 0x3FFFFF, emu.cpuType.snes, emu.memType.snesMemory)
emu.addMemoryCallback(function(addr) hit(addr) end, emu.callbackType.exec,
	0x808000, 0xBFFFFF, emu.cpuType.snes, emu.memType.snesMemory)

um.out("exec_frames.txt", "# frame insts playback(0204.8) 0201")
um.on_frame(function(f)
	um.out("exec_frames.txt", string.format("%d %d %d %02X", f, count,
		(um.r16(0x204) >> 8) & 1, um.r8(0x201)))
	count = 0
	if f >= MAXF then
		local addrs = {}
		for a in pairs(seen) do addrs[#addrs + 1] = a end
		table.sort(addrs)
		local s, p = nil, nil
		for _, a in ipairs(addrs) do
			if s == nil then
				s, p = a, a
			elseif a <= p + 4 then
				p = a
			else
				um.out("exec_pcs.txt", string.format("%06X %06X", s, p))
				s, p = a, a
			end
		end
		if s then um.out("exec_pcs.txt", string.format("%06X %06X", s, p)) end
		um.out("exec_frames.txt", string.format("# distinct instruction addresses %d", #addrs))
		um.stop(0)
	end
end)
