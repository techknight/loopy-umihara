-- Umihara Kawase for the Casio Loopy
-- Copyright (C) 2026 Derek Quenneville
-- SPDX-License-Identifier: GPL-2.0-or-later
--
-- census_input.lua: the execution census (mesen/exec_census.lua) for a run
-- driven by an input schedule, in segments (tools/census_input.py). Records
-- every instruction address the original runs, with the M/X widths and mode
-- of its first run in the segment and the game frame, as exec_census.lua's
-- exec_mx.txt (plus the frame), for content the attract demos never reach
-- (a published movie's per-game-frame schedule, tools/tas_bizlog.py). The
-- state is read only on an address's first run: reading it on every
-- instruction is more than Mesen's script time allows. An address that runs
-- with both widths shows as such only across runs or segments; a
-- UM_WIDTH_CHECK host build (src/snes/xlat.h) finds the rest.
--
-- Input as mesen/wram_trace.lua: INPUT="f:v,..." held until the next entry,
-- put into $0240 at 80:8134 (frame = 80:80EA passes; the pass after hook f
-- reads entry f + 1). Segments as mesen/wram_trace.lua: STATE (base64),
-- FRAME_BASE, STATE_FC from the previous segment's STATE_OUT.
-- Output: ref/<OUT>_mx.txt "ADDR MX MODE FRAME" lines (a pair may repeat
-- across segments; tools dedupe).

local MAXF = STOP_FRAME or 3000
local OUTP = (OUT or "census_input") .. "_mx.txt"
local W = emu.memType.snesWorkRam
local CPU = emu.cpuType.snes
local BUS = emu.memType.snesMemory

local frame = 0
local seen = {}

local function hit(addr)
	local a = addr & 0x7FFFFF
	if seen[a] then return end
	seen[a] = true
	local st = emu.getState()
	local ps = st["cpu.ps"]
	um.out(OUTP, string.format("%06X %d%d %s %d", a, (ps >> 5) & 1, (ps >> 4) & 1,
		st["cpu.emulationMode"] and "e" or "n", frame))
end

emu.addMemoryCallback(function(addr) hit(addr) end, emu.callbackType.exec,
	0x008000, 0x3FFFFF, CPU, BUS)
emu.addMemoryCallback(function(addr) hit(addr) end, emu.callbackType.exec,
	0x808000, 0xBFFFFF, CPU, BUS)

-- zeroed work RAM at power-on, as wram_trace.lua
local zeroed = STATE ~= nil
emu.addMemoryCallback(function()
	if zeroed then return end
	zeroed = true
	for i = 0, 0x1FFFF do emu.write(i, 0, W) end
end, emu.callbackType.exec, 0x808000, 0x808000, CPU, BUS)

local sched = {}
for f, v in string.gmatch(INPUT or "", "(%d+):(%x+)") do sched[#sched + 1] = { tonumber(f), tonumber(v, 16) } end
table.sort(sched, function(a, b) return a[1] < b[1] end)
local si = 1
local cur = 0
emu.addMemoryCallback(function()
	while sched[si] and sched[si][1] <= frame + 1 do cur = sched[si][2]; si = si + 1 end
	local v = (cur & 0xFFF0) | (((cur >> 8) & 0x40) << 1) | ((cur & 0x40) << 9)
	emu.write(0x240, v & 0xFF, W); emu.write(0x241, v >> 8, W)
	emu.write(0x242, 0, W); emu.write(0x243, 0, W)
end, emu.callbackType.exec, 0x808134, 0x808134, CPU, BUS)

local state_loaded, skip_repeat = false, true
emu.addMemoryCallback(function()
	if STATE and not state_loaded then
		state_loaded = true
		frame = FRAME_BASE
		emu.loadSavestate(um.unbase64(STATE))
		return
	end
	if STATE and skip_repeat then
		skip_repeat = false
		if emu.getState()["ppu.frameCount"] == STATE_FC then return end
	end
	frame = frame + 1
	if frame >= MAXF then
		if STATE_OUT then
			um.out(STATE_OUT, um.base64(emu.createSavestate()))
			um.out(STATE_OUT .. ".meta", string.format("%d %d", frame, emu.getState()["ppu.frameCount"]))
		end
		um.stop(0)
	end
end, emu.callbackType.exec, 0x8080EA, 0x8080EA, CPU, BUS)
