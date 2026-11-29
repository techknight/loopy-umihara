-- Umihara Kawase for the Casio Loopy
-- Copyright (C) 2026 Derek Quenneville
-- SPDX-License-Identifier: GPL-2.0-or-later
--
-- wram_trace.lua: at the kernel's wait for the next NMI (80:80ED, first
-- time in each frame that $0200 still equals A's low byte -- the same point
-- the port's frame hook uses, src/snes/run.c), log an FNV-1a hash of work
-- RAM $0000-$1FFF every frame and of $7E:2000-$7F:FFFF every 30th frame
-- ("-" otherwise: reading 128 KB through emu.read every frame outruns
-- Mesen's script time limit), plus some cells.
-- With DUMP_AT=n: hex dump of $0000-$1FFF at frame n (ref/wram_f<n>.hex);
-- with DUMP_HIGH=1 the dump covers all of work RAM.
-- Output: ref/wram_trace.txt

local MAXF = STOP_FRAME or 600

-- Mesen powers work RAM up with random bytes; reset (80:8000-806D) leaves
-- $7E:1800-19FF's edges and $7E:8000-FFFF uncleared. The port starts from
-- zeros, so the original is given zeros too, before its first instruction.
local zeroed = STATE ~= nil   -- a loaded state brings its own work RAM
emu.addMemoryCallback(function()
	if zeroed then return end
	zeroed = true
	for i = 0, 0x1FFFF do emu.write(i, 0, emu.memType.snesWorkRam) end
end, emu.callbackType.exec, 0x808000, 0x808000, emu.cpuType.snes, emu.memType.snesMemory)
local frame = 0
local last200 = -1
local W = emu.memType.snesWorkRam

-- The low hash leaves out (as 0, like the port's `umhost boot`) bytes no
-- code reads that differ with NMI timing (docs/port-design.md): $0200,
-- which counts NMIs (extra ones during long loads), and the unused part of
-- each stack -- below each task's saved S in its 64-byte area (tops
-- $1E38+$40n, S in $1F00+2n) and below the kernel's S down to $1F14.
local function fnv(first, last)
	local h = 2166136261
	for i = first, last do
		h = ((h ~ emu.read(i, W)) * 16777619) & 0xFFFFFFFF
	end
	return h
end

local function fnv_low(ksp)
	local dead = {}
	for n = 0, 3 do
		local top = 0x1E38 + 0x40 * n
		local s = um.r16(0x1F00 + 2 * n)
		for i = top - 0x3F, top do
			if i <= s then dead[i] = true end
		end
	end
	for i = 0x1F14, 0x1FFF do
		if i <= ksp then dead[i] = true end
	end
	dead[0x200] = true
	-- $1840-$19FF: the sound routines' work area, kept only in part by the
	-- port's replacement (src/snes/apu.c, docs/audio-port.md)
	for i = 0x1840, 0x19FF do dead[i] = true end
	local h = 2166136261
	for i = 0, 0x1FFF do
		local b = dead[i] and 0 or emu.read(i, W)
		h = ((h ~ b) * 16777619) & 0xFFFFFFFF
	end
	return h
end

-- INPUT="420:1000,426:0": frame:SNES pad word ($4218 | $4219 << 8), held
-- until the next entry -- the same schedule `UM_INPUT` gives `umhost boot`.
-- Mesen's controller input does not reach the game in test-runner mode, so
-- the pad is put in at 80:8134, after the kernel has built $0240 from
-- $4218 (80:80FB-812B: bits & $FFF0, Y copied to $0080, X to $8000; $4016
-- bit 0 reads 0). The pass after frame f's hook reads the pad for f + 1.
-- The pad cells are set on every run, with or without a schedule: the
-- kernel also ORs $4016/$4017 bit 0 into $0240/$0242 (80:8123-8131), and
-- what Mesen returns there follows devices on the PC (on 2026-09-15 it
-- turned from 0 to 1 between two runs). The port models a SNES with
-- nothing on the ports, so pad 1 is the schedule (or 0) and pad 2 is 0.
local sched = {}
for f, v in string.gmatch(INPUT or "", "(%d+):(%x+)") do
	sched[#sched + 1] = { tonumber(f), tonumber(v, 16) }
end
table.sort(sched, function(a, b) return a[1] < b[1] end)
emu.addMemoryCallback(function()
	local raw = 0
	for _, e in ipairs(sched) do
		if e[1] <= frame + 1 then raw = e[2] else break end
	end
	local v = (raw & 0xFFF0) | (((raw >> 8) & 0x40) << 1) | ((raw & 0x40) << 9)
	emu.write(0x240, v & 0xFF, W)
	emu.write(0x241, v >> 8, W)
	emu.write(0x242, 0, W)
	emu.write(0x243, 0, W)
end, emu.callbackType.exec, 0x808134, 0x808134, emu.cpuType.snes, emu.memType.snesMemory)

-- SHOT_EVERY=n SHOT_TAG=name: screenshot at the end of every n-th frame
-- (named by the frame being finished, as mesen/screen_trace2.lua does).
if SHOT_EVERY then
	local at_start = -1
	emu.addEventCallback(function() at_start = frame end, emu.eventType.startFrame)
	emu.addEventCallback(function()
		local f = at_start + 1
		if f > 0 and f % SHOT_EVERY == 0 then
			um.shot(string.format("snes/%s/f%05d.png", SHOT_TAG or "wram_trace", f))
		end
	end, emu.eventType.endFrame)
end

local OUTF = OUT_NAME or "wram_trace.txt"
um.out(OUTF, "# frame low(0000-1FFF) high(2000-1FFFF,every30) 0200 023E 025B 0204 0240 cgram oam vram(every30)")

local function fnv_mem(mem, first, last)
	local h = 2166136261
	for i = first, last do
		h = ((h ~ emu.read(i, mem)) * 16777619) & 0xFFFFFFFF
	end
	return h
end
-- 80:80EA (LDA $0200) runs once a frame, just before the wait loop at
-- 80:80ED; neither instruction writes memory, so work RAM here is what the
-- port's hook sees. (Hooking 80:80ED itself meant thousands of callbacks a
-- frame and Mesen stopped the script.)
-- Segments (the test runner stops a long script by itself, ~26000 frames of
-- this trace): STATE (base64, --define-file), FRAME_BASE and STATE_FC from
-- the previous segment's STATE_OUT files continue its run. The state was
-- made in this callback at frame FRAME_BASE, so after loading it the
-- callback fires once more for that frame (same emulated frame count) and
-- that repeat is skipped.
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
	local v200 = um.r8(0x200)
	frame = frame + 1
	local high = "-"
	if frame % 30 == 0 then high = string.format("%08X", fnv(0x2000, 0x1FFFF)) end
	local ksp = emu.getState()["cpu.sp"]
	local vram = "-"
	if frame % 30 == 0 then vram = string.format("%08X", fnv_mem(emu.memType.snesVideoRam, 0, 0xFFFF)) end
	um.out(OUTF, string.format("%d %08X %s %02X %04X %02X %04X %04X %08X %08X %s", frame,
		fnv_low(ksp), high, v200, um.r16(0x23E), um.r8(0x25B),
		um.r16(0x204), um.r16(0x240),
		fnv_mem(emu.memType.snesCgRam, 0, 0x1FF), fnv_mem(emu.memType.snesSpriteRam, 0, 0x21F), vram))
	if DUMP_AT and frame == DUMP_AT then
		local last = DUMP_HIGH and 0x1FFFF or 0x1FFF
		local t = {}
		for i = 0, last do
			t[#t + 1] = string.format("%02X", emu.read(i, W))
			if #t == 32 then
				um.out(string.format("wram_f%d.hex", frame), string.format("%05X ", i - 31) .. table.concat(t))
				t = {}
			end
		end
	end
	if frame >= MAXF then
		if STATE_OUT then
			um.out(STATE_OUT, um.base64(emu.createSavestate()))
			um.out(STATE_OUT .. ".meta", string.format("%d %d", frame, emu.getState()["ppu.frameCount"]))
		end
		um.stop(0)
	end
end, emu.callbackType.exec, 0x8080EA, 0x8080EA, emu.cpuType.snes, emu.memType.snesMemory)
