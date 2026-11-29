-- Umihara Kawase for the Casio Loopy
-- Copyright (C) 2026 Derek Quenneville
-- SPDX-License-Identifier: GPL-2.0-or-later
--
-- cmd_probe.lua: the 65816 -> SPC700 sound command stream, logged.
--
-- Why audio_probe.lua's write callback on $2140 never fired: the sound
-- routines run with DB = $1D (9D:800F-8012 and 9D:80E6-80E9: LDA #$1D;
-- PHA; PLB), so `STA $2140` writes CPU address $1D:2140, and Mesen matches
-- memory callbacks on the full 24-bit address; a range of $002140 sees only
-- bank $00. This probe counts port writes in banks $00, $1D and $80 to show
-- it, and logs every command at the dispatcher (1D:80DA; the code runs in
-- bank $1D, JSL $1D:8004 at every call site).
--
-- Per command (ref/<OUT>): frame, SPC tick (sum of T0OUT reads), command,
-- parameter, $1906 (last song), $1A00, caller (JSL site), whether the
-- command-2 upload ran (1D:8137), port-write counts per bank, and what the
-- SPC dispatcher saw ($0E07: $1D command, $1E parameter).
-- Effect requests at 80:8968 (A, $1A04, $1A06, $2143 as read at 80:8984)
-- and whether 80:8996 took them; SPC status bit 0 set ($0E56) / cleared
-- ($0BDE), $14 zeroed ($0F84 by commands 2/3, $15E4 by a fade's end).
--
-- Defines: INPUT="f:pad,..." (pad schedule, as wram_trace.lua), STOP_FRAME,
-- OUT (default audio/cmd_log.txt), FORCE_END=frame (at that frame: field
-- $025B = $26, whose next-field bytes are $FF, and $0202 |= $C000 as the exit
-- 80:A8FB sets, so the top level takes the ending 80:8618), SKIP_CREDITS=1
-- ($0270 = $0CF0 the first time 82:D02B runs after 82:CFE0 cleared it).

local OUTF = OUT or "audio/cmd_log.txt"
local STOPF = STOP_FRAME or 1300
local W = emu.memType.snesWorkRam
local SNES = emu.cpuType.snes
local BUS = emu.memType.snesMemory
local SPC = emu.cpuType.spc
local SMEM = emu.memType.spcMemory
local SRAM_ = emu.memType.spcRam

local function log(s) um.out(OUTF, s) end

-- zeroed work RAM at power-on, as wram_trace.lua
local zeroed = false
emu.addMemoryCallback(function()
	if zeroed then return end
	zeroed = true
	for i = 0, 0x1FFFF do emu.write(i, 0, W) end
end, emu.callbackType.exec, 0x808000, 0x808000, SNES, BUS)

-- frame count at 80:80EA and pad at 80:8134, as wram_trace.lua
local frame = 0
emu.addMemoryCallback(function() frame = frame + 1
	if FORCE_END and frame == FORCE_END then
		log(string.format("%d FORCE field %02X -> 26, $0202 %04X |= C000", frame, um.r8(0x25B), um.r16(0x202)))
		emu.write(0x25B, 0x26, W)
		local v = um.r16(0x202) | 0xC000
		emu.write(0x202, v & 0xFF, W); emu.write(0x203, v >> 8, W)
	end
end, emu.callbackType.exec, 0x8080EA, 0x8080EA, SNES, BUS)
local sched = {}
for f, v in string.gmatch(INPUT or "", "(%d+):(%x+)") do sched[#sched + 1] = { tonumber(f), tonumber(v, 16) } end
table.sort(sched, function(a, b) return a[1] < b[1] end)
emu.addMemoryCallback(function()
	local raw = 0
	for _, e in ipairs(sched) do if e[1] <= frame + 1 then raw = e[2] else break end end
	local v = (raw & 0xFFF0) | (((raw >> 8) & 0x40) << 1) | ((raw & 0x40) << 9)
	emu.write(0x240, v & 0xFF, W); emu.write(0x241, v >> 8, W)
	emu.write(0x242, 0, W); emu.write(0x243, 0, W)
end, emu.callbackType.exec, 0x808134, 0x808134, SNES, BUS)

-- SPC tick count
local ticks = 0
emu.addMemoryCallback(function(a, v) ticks = ticks + v end, emu.callbackType.read, 0xFD, 0xFD, SPC, SMEM)

-- port writes per bank
local pw = { [0x00] = 0, [0x1D] = 0, [0x80] = 0 }
local first2140 = {}
for _, bank in ipairs({ 0x00, 0x1D, 0x80 }) do
	emu.addMemoryCallback(function(addr, value)
		pw[bank] = pw[bank] + 1
		if (addr & 0xFFFF) == 0x2140 and #first2140 < 3 and value ~= 0 then first2140[#first2140 + 1] = value end
	end, emu.callbackType.write, (bank << 16) | 0x2140, (bank << 16) | 0x2143, SNES, BUS)
end

local cur = nil
local function flush()
	if not cur then return end
	local f2 = {}
	for _, v in ipairs(first2140) do f2[#f2 + 1] = string.format("%02X", v) end
	log(string.format("   -> upload=%s spc_saw=%s ports@00=%d @1D=%d @80=%d first2140=%s $1906after=%02X",
		cur.upload and "yes" or "no", cur.spc or "-", pw[0x00], pw[0x1D], pw[0x80],
		table.concat(f2, ","), um.r8(0x1906)))
	cur = nil
end
-- 1D:8129 is the dispatcher's RTS: the command is done
emu.addMemoryCallback(function() flush() end, emu.callbackType.exec, 0x1D8129, 0x1D8129, SNES, BUS)

local keys_dumped = false
emu.addMemoryCallback(function()
	flush()
	local st = emu.getState()
	if not keys_dumped then
		keys_dumped = true
		local ks = {}
		for k, _ in pairs(st) do if k:sub(1, 4) == "cpu." then ks[#ks + 1] = k end end
		table.sort(ks)
		log("# cpu state keys: " .. table.concat(ks, " "))
	end
	local sp = st["cpu.sp"]
	-- S+1,S+2: JSR from 1D:8004; S+3..S+5: the JSL into 1D:8004 (return - 1)
	local ret = um.r8(sp + 3) | (um.r8(sp + 4) << 8) | (um.r8(sp + 5) << 16)
	local site = ret - 3
	pw[0x00], pw[0x1D], pw[0x80] = 0, 0, 0
	first2140 = {}
	log(string.format("%d t%d CMD %d param %d  $1906=%02X $1A00=%04X from %02X:%04X",
		frame, ticks, um.r8(0x1900), um.r8(0x1902), um.r8(0x1906), um.r16(0x1A00),
		(site >> 16) & 0xFF, site & 0xFFFF))
	cur = { upload = false }
end, emu.callbackType.exec, 0x1D80DA, 0x1D80DA, SNES, BUS)

emu.addMemoryCallback(function() if cur then cur.upload = true end end,
	emu.callbackType.exec, 0x1D8137, 0x1D8137, SNES, BUS)

-- what the SPC dispatcher saw ($0E07: after MOV $1E,A; port 0 was nonzero)
emu.addMemoryCallback(function()
	local s = string.format("%d/%d", emu.read(0x1D, SRAM_), emu.read(0x1E, SRAM_))
	if cur then cur.spc = (cur.spc and (cur.spc .. "+") or "") .. s
	else log(string.format("%d t%d SPC dispatch %s (no 65816 command open)", frame, ticks, s)) end
end, emu.callbackType.exec, 0x0E07, 0x0E07, SPC, SMEM)

-- effect requests
local req = nil
emu.addMemoryCallback(function()
	local st = emu.getState()
	local sp = st["cpu.sp"]
	local ret = um.r8(sp + 1) | (um.r8(sp + 2) << 8) | (um.r8(sp + 3) << 16)
	req = { r = st["cpu.a"] & 0xFF, site = ret - 3, prio_before = um.r16(0x1A04), pend = um.r16(0x1A06), s2143 = nil }
end, emu.callbackType.exec, 0x808968, 0x808968, SNES, BUS)
emu.addMemoryCallback(function()
	if req then req.s2143 = emu.getState()["cpu.a"] & 0xFF end
end, emu.callbackType.exec, 0x808987, 0x808987, SNES, BUS)
emu.addMemoryCallback(function()
	if req then req.taken = true end
end, emu.callbackType.exec, 0x808996, 0x808996, SNES, BUS)
emu.addMemoryCallback(function()
	if not req then return end
	log(string.format("%d t%d REQ %02X from %02X:%04X  $1A04 %04X->%04X  $1A06 was %04X  $2143=%s  %s",
		frame, ticks, req.r, (req.site >> 16) & 0xFF, req.site & 0xFFFF, req.prio_before, um.r16(0x1A04), req.pend,
		req.s2143 and string.format("%02X", req.s2143) or "not read", req.taken and "TAKEN" or "refused"))
	req = nil
end, emu.callbackType.exec, 0x8089A7, 0x8089A7, SNES, BUS)

-- SPC status bit 0 and $14 clears
local function spcev(name)
	return function()
		log(string.format("%d t%d SPC %s  $14=%02X", frame, ticks, name, emu.read(0x14, SRAM_)))
	end
end
emu.addMemoryCallback(spcev("$0E56 set bit0 (effect start)"), emu.callbackType.exec, 0x0E58, 0x0E58, SPC, SMEM)
emu.addMemoryCallback(spcev("$0BDE clear bit0 (effect voice end)"), emu.callbackType.exec, 0x0BE0, 0x0BE0, SPC, SMEM)
emu.addMemoryCallback(spcev("$15E4 fade end, $14=0"), emu.callbackType.exec, 0x15E6, 0x15E6, SPC, SMEM)
emu.addMemoryCallback(function()
	log(string.format("%d t%d SPC $0F74 stop all, $14=0 (command 2/3)", frame, ticks))
end, emu.callbackType.exec, 0x0F74, 0x0F74, SPC, SMEM)

-- command 4 handlers that start a fade ($0F02, params 1-3) or a half fade ($0F1D, $0F2B)
emu.addMemoryCallback(spcev("$0F02 fade to 0 starts"), emu.callbackType.exec, 0x0F02, 0x0F02, SPC, SMEM)
emu.addMemoryCallback(spcev("$0F1D half fade starts"), emu.callbackType.exec, 0x0F1D, 0x0F1D, SPC, SMEM)
emu.addMemoryCallback(spcev("$0F2B fade back starts"), emu.callbackType.exec, 0x0F2B, 0x0F2B, SPC, SMEM)
-- the 65816's echo wait for commands 1 and >= 4: the port-0 value it accepted
-- and the SPC's own last echo ($1D) at that moment
local function echo_check(name)
	return function()
		log(string.format("%d t%d %s echo accepted: $2140 reads %02X, SPC $1D=%02X, SPC pc=%04X",
			frame, ticks, name, um.b8(0x2140), emu.read(0x1D, SRAM_), emu.getState()["spc.pc"] or -1))
	end
end
emu.addMemoryCallback(echo_check("cmd>=4"), emu.callbackType.exec, 0x1D8181, 0x1D8181, SNES, BUS)

-- after a fade's end: where did $15F3-$15FA store (SPC X), and the music
-- group's state then and every 60 frames for 400 frames
local function music_state()
	local act = {}
	for v = 0, 7 do act[#act + 1] = string.format("%02X", emu.read(0x4F + 0x10 + 2 * v, SRAM_)) end
	return string.format("$0E=%02X $0218/9=%02X%02X $0228/9=%02X%02X $022E=%02X $4F+X(music)=%s",
		emu.read(0x0E, SRAM_), emu.read(0x219, SRAM_), emu.read(0x218, SRAM_),
		emu.read(0x229, SRAM_), emu.read(0x228, SRAM_), emu.read(0x22E, SRAM_), table.concat(act, " "))
end
local fade_end_frame = nil
local fade_ended = false
emu.addMemoryCallback(function() fade_ended = true end, emu.callbackType.exec, 0x15E6, 0x15E6, SPC, SMEM)
emu.addMemoryCallback(function()
	if not fade_ended then return end
	fade_ended = false
	local st = emu.getState()
	log(string.format("%d t%d SPC $15F3 after fade end: X=%02X $26=%02X $28=%02X target $47=%02X",
		frame, ticks, st["spc.x"] or -1, emu.read(0x26, SRAM_), emu.read(0x28, SRAM_), emu.read(0x47, SRAM_)))
	fade_end_frame = frame
end, emu.callbackType.exec, 0x15F3, 0x15F3, SPC, SMEM)
local fade_pending_log = false
emu.addMemoryCallback(function()
	if fade_end_frame == frame and not fade_pending_log then
		fade_pending_log = true
		log(string.format("%d t%d SPC $1602 %s", frame, ticks, music_state()))
	end
end, emu.callbackType.exec, 0x1602, 0x1602, SPC, SMEM)
emu.addMemoryCallback(function()
	if fade_end_frame and frame > fade_end_frame and (frame - fade_end_frame) % 60 == 0 and frame - fade_end_frame <= 400 then
		log(string.format("%d t%d music %s", frame, ticks, music_state()))
	end
	if fade_end_frame and frame - fade_end_frame > 400 then fade_end_frame = nil; fade_pending_log = false end
end, emu.callbackType.exec, 0x8080EA, 0x8080EA, SNES, BUS)

-- music group stopped ($125E with $0F = 1 -> $0E = 0)
emu.addMemoryCallback(function()
	log(string.format("%d t%d SPC $1266 music group stopped ($0E=0)", frame, ticks))
end, emu.callbackType.exec, 0x1266, 0x1266, SPC, SMEM)

-- ending path markers
local cleared = false
emu.addMemoryCallback(function() log(string.format("%d ENDING 80:8618", frame)) end,
	emu.callbackType.exec, 0x808618, 0x808618, SNES, BUS)
emu.addMemoryCallback(function() cleared = true; log(string.format("%d 82:CFE0 credits start ($0270=0)", frame)) end,
	emu.callbackType.exec, 0x82CFE0, 0x82CFE0, SNES, BUS)
emu.addMemoryCallback(function()
	if SKIP_CREDITS and cleared then
		cleared = false
		emu.write(0x270, 0xF0, W); emu.write(0x271, 0x0C, W)
		log(string.format("%d SKIP_CREDITS $0270 = 0CF0", frame))
	end
end, emu.callbackType.exec, 0x82D02B, 0x82D02B, SNES, BUS)
emu.addMemoryCallback(function() log(string.format("%d 82:D061 $0270=%04X (fade, command 4/3)", frame, um.r16(0x270))) end,
	emu.callbackType.exec, 0x82D061, 0x82D061, SNES, BUS)
emu.addMemoryCallback(function() log(string.format("%d 80:86D5 credits loop exit $0270=%04X", frame, um.r16(0x270))) end,
	emu.callbackType.exec, 0x8086D5, 0x8086D5, SNES, BUS)
emu.addMemoryCallback(function() log(string.format("%d 80:86F5 JSL 80:88E5, $1906=%02X", frame, um.r8(0x1906))) end,
	emu.callbackType.exec, 0x8086F5, 0x8086F5, SNES, BUS)
emu.addMemoryCallback(function() log(string.format("%d 82:DC3A, $1A00=%04X", frame, um.r16(0x1A00))) end,
	emu.callbackType.exec, 0x82DC3A, 0x82DC3A, SNES, BUS)
emu.addMemoryCallback(function()
	log(string.format("%d 80:891D 80:8907 takes the fade-and-wait path", frame))
end, emu.callbackType.exec, 0x80891D, 0x80891D, SNES, BUS)
emu.addMemoryCallback(function()
	log(string.format("%d 80:8937 80:8907 command 3 + 2 ($1A00=%04X)", frame, um.r16(0x1A00)))
end, emu.callbackType.exec, 0x808937, 0x808937, SNES, BUS)

emu.addMemoryCallback(function()
	if frame >= STOPF then flush(); um.stop(0) end
end, emu.callbackType.exec, 0x8080EA, 0x8080EA, SNES, BUS)

log("# frame tSPCtick event")
