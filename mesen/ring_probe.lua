-- Umihara Kawase for the Casio Loopy
-- Copyright (C) 2026 Derek Quenneville
-- SPDX-License-Identifier: GPL-2.0-or-later
--
-- ring_probe.lua: verification run for docs/disasm.md (game over 82:DCD7/82:DDAD,
-- the credits 82:D02B, $0202 bit 11, the recording ring at $7E:B000).
-- Input is put into $0240 at 80:8134 (as wram_trace.lua does); a time-over
-- death, a forced exit into the ending ($025B forced to $26, whose exits are
-- $FF), the credits, the game over, the attract demo and a second new game.
-- Output: <ref>/verify2.txt, shots in <shots>/re-disasm2/
local W = emu.memType.snesWorkRam
local OUT = "verify2.txt"
local frame = 0
local function log(t) um.out(OUT, string.format("f%05d %s", frame, t)) end
local function rw(i) return um.r16(0xB000 + (i & 0x7FE)) end

-- pads ------------------------------------------------------------------
local pads = { { 420, 425, 0x1000 } }
local function press(at, len, word) pads[#pads + 1] = { at, at + len - 1, word } end
local padnow = 0
emu.addMemoryCallback(function()
	local v = 0
	for _, p in ipairs(pads) do
		if frame + 1 >= p[1] and frame + 1 <= p[2] then v = v | p[3] end
	end
	padnow = v
	emu.write(0x240, v & 0xFF, W)
	emu.write(0x241, v >> 8, W)
	emu.write(0x242, 0, W)
	emu.write(0x243, 0, W)
end, emu.callbackType.exec, 0x808134, 0x808134)

local function on(addr, fn) emu.addMemoryCallback(fn, emu.callbackType.exec, addr, addr) end

-- $0202 bit 11: every read, by PC, and when bit 11 changes -------------
local reads, rorder = {}, {}
emu.addMemoryCallback(function(a, v)
	local s = emu.getState()
	local b11 = (um.r8(0x203) >> 3) & 1
	local key = string.format("%02X:%04X cell=%04X bit11=%d", s["cpu.k"], s["cpu.pc"], a & 0xFFFF, b11)
	if not reads[key] then reads[key] = { n = 0, first = frame }; rorder[#rorder + 1] = key end
	reads[key].n = reads[key].n + 1
end, emu.callbackType.read, 0x0202, 0x0203, emu.cpuType.snes, W)
local last11 = 0
emu.addMemoryCallback(function(a, v)
	local b = (v >> 3) & 1
	if b ~= last11 then
		local s = emu.getState()
		log(string.format("$0202 bit 11 %d -> %d, write by PC %02X:%04X", last11, b, s["cpu.k"], s["cpu.pc"]))
		last11 = b
	end
end, emu.callbackType.write, 0x0203, 0x0203, emu.cpuType.snes, W)

-- recording ring --------------------------------------------------------
local E, rec, recording = -1, {}, false
local marker_E = -1
local function ringstate(tag)
	log(string.format("%s: T=$%04X H=$%04X $0262=$%04X", tag, um.r16(0xAFFC), um.r16(0xAFFE), um.r16(0x262)))
end
on(0x80854E, function()
	marker_E = um.r16(0xAFFE)
	ringstate("new game, before 82:C57A")
end)
on(0x808552, function()
	if marker_E < 0 then return end
	local e = marker_E
	marker_E = -1
	ringstate("after 82:C57A")
	local H = um.r16(0xAFFE)
	log(string.format("  marker: word[E+2]=$%04X word[E+4]=$%04X; head word[H]=$%04X word[H+2]=$%04X; ring[0..3]=%04X %04X",
		rw(e + 2), rw(e + 4), rw(H), rw(H + 2), rw(0), rw(2)))
	if T3 then finish() end
end)
on(0x808584, function()
	E = um.r16(0xAFFE)
	rec = {}
	log(string.format("pass: after 82:C5BC E=$%04X word[E+2]=$%04X word[E+4]=$%04X word[E+6]=$%04X $0262=$%04X T=$%04X",
		E, rw(E + 2), rw(E + 4), rw(E + 6), um.r16(0x262), um.r16(0xAFFC)))
end)
on(0x808B4E, function()
	local p = um.r16(0x240)
	rec[#rec + 1] = ((p >> 8) & 0x8F) | ((p & 0xA0) >> 1)
end)
local function check_close(tag)
	local N = rw(E + 2)
	local H = um.r16(0xAFFE)
	log(string.format("%s: E=$%04X word[E]=$%04X word[E+2]=$%04X word[E+4]=$%04X word[E+6]=$%04X H=$%04X word[H]=$%04X word[H+2]=$%04X $0262=$%04X T=$%04X",
		tag, E, rw(E), N, rw(E + 4), rw(E + 6), H, rw(H), rw(H + 2), um.r16(0x262), um.r16(0xAFFC)))
	-- expand the records E+8 .. N-2 and compare with the frames recorded
	local exp = {}
	local i = E + 8
	local nrec = 0
	while ((i - N) & 0x7FE) ~= 0 do
		local w = rw(i)
		local b, c = w & 0xFF, w >> 8
		for _ = 1, c do exp[#exp + 1] = b end
		nrec = nrec + 1
		i = i + 2
	end
	local same = (#exp == #rec)
	local firstdiff = -1
	for k = 1, math.min(#exp, #rec) do
		if exp[k] ~= rec[k] then same = false; firstdiff = k; break end
	end
	log(string.format("  records E+8..N-2: %d records, %d frames; frames seen at 80:8B4E: %d; equal=%s firstdiff=%d",
		nrec, #exp, #rec, tostring(same), firstdiff))
	local t = {}
	local j = E + 8
	for _ = 1, math.min(nrec, 12) do t[#t + 1] = string.format("%04X", rw(j)); j = j + 2 end
	log("  first records: " .. table.concat(t, " "))
end
on(0x808598, function() check_close("lost try, after 82:C53D") end)
on(0x8085C6, function() check_close("exit, after 82:C51F") end)

-- game over -------------------------------------------------------------
local go_at, go_frames = -1, 0
on(0x82DC3A, function() go_at = frame; log("game over 82:DC3A") end)
on(0x82DC6F, function()
	local n = 0
	for e = 0, 127 do if um.r8(0x1BE1 + 4 * e) ~= 0xE0 then n = n + 1 end end
	log(string.format("after 82:DCD7: OAM entries with Y!=$E0: %d; high table $1DE0-$1DFF: %s; $7E:5222=$%04X $0250=$%04X",
		n, um.hex(0x1DE0, 32), um.r16(0x5222), um.r16(0x250)))
end)
local gof = {}
on(0x82DDCB, function()
	if #gof < 70 then
		local s = emu.getState()
		gof[#gof + 1] = string.format("%04X", s["cpu.a"])
	end
end)

-- credits ---------------------------------------------------------------
local cr_at = -1
on(0x82CFE0, function() cr_at = frame; log("82:CFE0") end)
local samples = { [0x30] = true, [0x100] = true, [0x500] = true, [0xA00] = true, [0xCC0] = true }
local sampled = {}
on(0x82D09E, function()
	local s0270 = um.r16(0x270)
	if samples[s0270] and um.r16(0x274) & 0xFF == 0 and not sampled[s0270 .. ":" .. frame] then
		local s = emu.getState()
		log(string.format("credits $0270=$%04X line $96=%d y(A)=$%04X ptr(Y)=82:%04X", s0270, um.r16(0x96), s["cpu.a"], s["cpu.y"]))
	end
end)
local q_calls, q_stores, q_frame_max, q_drop_frames = 0, 0, 0, 0
local fq_calls, fq_stores = 0, 0
on(0x808AA4, function() fq_calls = fq_calls + 1 end)
on(0x808AB0, function() fq_stores = fq_stores + 1 end)
local runs, runs_frame, runs_max, runs_logged, runs_bad = 0, 0, 0, 0, 0
on(0x82D10B, function()
	local s = emu.getState()
	local a, x, y = s["cpu.a"], s["cpu.x"], s["cpu.y"]
	if a - 0xC000 ~= 2 * x or y % 32 ~= 0 then runs_bad = runs_bad + 1 end
	runs = runs + 1
	runs_frame = runs_frame + 1
	if runs_logged < 25 then
		runs_logged = runs_logged + 1
		log(string.format("  run: src $7E:%04X VRAM $%04X size $%04X (tiles %d-%d)", a, x, y, x // 16, x // 16 + y // 32 - 1))
	end
end)
local allocS, allocB, maxS, minB = 0, 0, 0, 0x1000
on(0x82D31C, function() local s = emu.getState(); allocS = allocS + 1; if s["cpu.y"] > maxS then maxS = s["cpu.y"] end end)
on(0x82D3B3, function() local s = emu.getState(); allocB = allocB + 1; if s["cpu.y"] < minB then minB = s["cpu.y"] end end)
local emit_try, emit_ok, emit_frame_max, ef = 0, 0, 0, 0
on(0x82D402, function() emit_try = emit_try + 1 end)
on(0x82D40A, function() emit_ok = emit_ok + 1; ef = ef + 1 end)
local crshot = {}

-- states and schedule ---------------------------------------------------
local titles, fields = 0, 0
local force_exit_at = -1
on(0x80EBC6, function()
	titles = titles + 1
	log("title " .. titles)
	if titles == 3 then T3 = true; press(frame + 60, 6, 0x1000) end
end)
on(0x8088B2, function() log("attract 80:88B2") end)
on(0x808618, function() log("ending 80:8618") end)
on(0x8085C2, function()
	emu.write(0x025B, 0x26, W)
	emu.write(0x043B, 0x00, W)
	log("exit: forced $025B=26 $043B=0")
end)
on(0x808778, function()
	fields = fields + 1
	log("field loop start " .. fields)
	if fields == 1 then
		press(frame + 20, 30, 0x0100)
		press(frame + 55, 8, 0x8000)
		press(frame + 70, 20, 0x0200)
		press(frame + 100, 6, 0x1000)
		press(frame + 180, 6, 0x1000)
		press(frame + 200, 25, 0x0100)
		local t = frame + 300
		um.on_frame(function(f)
			if f == t then emu.write(0x026E, 0x02, W); emu.write(0x026F, 0x00, W); log("  forced time 0:02") end
		end)
	elseif fields == 2 then
		press(frame + 10, 40, 0x0200)
		press(frame + 60, 5, 0x0080)
		force_exit_at = frame + 120
	end
end)
emu.addMemoryCallback(function()
	if force_exit_at >= 0 and frame >= force_exit_at then
		force_exit_at = -1
		local v = um.r16(0x202) | 0xC000
		emu.write(0x202, v & 0xFF, W)
		emu.write(0x203, v >> 8, W)
		log("  forced $0202 |= C000")
	end
end, emu.callbackType.exec, 0x8087D6, 0x8087D6)

um.on_frame(function(f)
	frame = f
	if cr_at >= 0 and go_at < 0 then
		if fq_calls > fq_stores then q_drop_frames = q_drop_frames + 1 end
		if fq_stores > q_frame_max then q_frame_max = fq_stores end
		if runs_frame > runs_max then runs_max = runs_frame end
		if ef > emit_frame_max then emit_frame_max = ef end
		local rel = f - cr_at
		if rel == 400 or rel == 2000 or rel == 6500 then um.shot(string.format("re-disasm2/credits_f%05d.png", f)) end
	end
	if go_at >= 0 and f - go_at == 60 then um.shot(string.format("re-disasm2/gameover_f%05d.png", f)) end
	q_calls = q_calls + fq_calls; q_stores = q_stores + fq_stores
	fq_calls, fq_stores, runs_frame, ef = 0, 0, 0, 0
	if f >= 25000 then finish() end
end)

function finish()
	log("game-over frame sources at 82:DDCB: " .. table.concat(gof, " "))
	log(string.format("credits: runs queued %d (bad %d), max runs/frame %d; queue stores max/frame %d, frames with a dropped queue entry %d",
		runs, runs_bad, runs_max, q_frame_max, q_drop_frames))
	log(string.format("credits: small allocs %d (max slot $%02X), big allocs %d (min group slot $%02X); sprites tried %d, placed %d, max/frame %d",
		allocS, maxS, allocB, minB, emit_try, emit_ok, emit_frame_max))
	for _, k in ipairs(rorder) do
		um.out(OUT, string.format("R %s n=%d first=f%05d", k, reads[k].n, reads[k].first))
	end
	log("end")
	um.stop(0)
end
