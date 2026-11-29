-- Umihara Kawase for the Casio Loopy
-- Copyright (C) 2026 Derek Quenneville
-- SPDX-License-Identifier: GPL-2.0-or-later
--
-- rtl_probe.lua: verification for docs/disasm.md (80:85F1 JSR 80:909D, which
-- ends in RTL). Start a game at frame 420, force an exit after 120 field
-- frames with $0252 = 0 (session time used up), and log where execution
-- continues after 80:909D's RTL, with S and the program bank.
-- Output: <ref>/rtl.txt
local W = emu.memType.snesWorkRam
local OUT = "rtl.txt"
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

local force_exit_at, fields, after = -1, 0, -1
emu.addMemoryCallback(function()
	fields = fields + 1
	if fields == 1 then force_exit_at = frame + 120 end
	local s = emu.getState()
	log(string.format("field loop start #%d K=%02X S=%04X", fields, s["cpu.k"], s["cpu.sp"]))
	if fields == 2 then after = frame + 300 end
end, emu.callbackType.exec, 0x008778, 0x008778)
emu.addMemoryCallback(function()
	fields = fields + 1
	if fields == 1 then force_exit_at = frame + 120 end
	local s = emu.getState()
	log(string.format("field loop start #%d K=%02X S=%04X", fields, s["cpu.k"], s["cpu.sp"]))
	if fields == 2 then after = frame + 300 end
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
	emu.write(0x0252, 0, W)
	emu.write(0x0253, 0, W)
	local s = emu.getState()
	log(string.format("exit 80:85C2: forced $0252=0; S=%04X $1E3E-$1E42=%s", s["cpu.sp"], um.hex(0x1E3E, 5)))
end, emu.callbackType.exec, 0x8085C2, 0x8085C2)
for _, a in ipairs({ 0x8090AE, 0x8085F4, 0x0085F4, 0x808552, 0x008552, 0x80855A, 0x00855A }) do
	emu.addMemoryCallback(function()
		local s = emu.getState()
		log(string.format("exec %02X:%04X K=%02X DB=%02X S=%04X", (a >> 16) & 0xFF, a & 0xFFFF,
			s["cpu.k"], s["cpu.dbr"], s["cpu.sp"]))
	end, emu.callbackType.exec, a, a)
end
um.on_frame(function(f)
	frame = f
	if after >= 0 and f >= after then
		log(string.format("still running: $0250=%04X $025B=%02X", um.r16(0x250), um.r8(0x25B)))
		um.stop(0)
	end
	if f >= 5000 then um.stop(1) end
end)
