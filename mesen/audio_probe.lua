-- Umihara Kawase for the Casio Loopy
-- Copyright (C) 2026 Derek Quenneville
-- SPDX-License-Identifier: GPL-2.0-or-later
--
-- audio_probe.lua: no input from power-on through the title's music
-- (song 5, 80:EC16). Verifies docs/audio.md against the running driver:
--   * every SPC700 read of T0OUT ($FD) is summed, giving the driver's own
--     2 ms tick count (the main loop at $07AD);
--   * every DSP write the driver makes (DSPADDR $F2 latched, DSPDATA $F3)
--     to KON, KOFF, a voice's SRCN or PITCH, logged with that tick count
--     and the frame, KON/KOFF only when nonzero;
--   * $2140-$2143 command writes from the 65816 (port 0 nonzero);
--   * a full SPC RAM dump at DUMP_FRAME (default 1200).
-- Output: ref/audio/dsp_log.txt, ref/audio/spc_ram_f<frame>.hex
-- Compare with tools/um_seq.py --check-log and tools/um_spc.py --compare.

local DUMP = DUMP_FRAME or 1200
local STOPF = STOP_FRAME or 1300
local SPC = emu.cpuType.spc
local SMEM = emu.memType.spcMemory

local ticks = 0
local dspaddr = 0
local LOG = "audio/dsp_log.txt"

um.out(LOG, "# tick frame kind reg value   (tick = sum of T0OUT reads)")

emu.addMemoryCallback(function(addr, value)
	ticks = ticks + value
end, emu.callbackType.read, 0xFD, 0xFD, SPC, SMEM)

emu.addMemoryCallback(function(addr, value)
	dspaddr = value
end, emu.callbackType.write, 0xF2, 0xF2, SPC, SMEM)

emu.addMemoryCallback(function(addr, value)
	local r = dspaddr & 0x7F
	local lo = r & 0x0F
	if r == 0x4C or r == 0x5C then
		if value ~= 0 then
			um.out(LOG, string.format("%d %d %s %02X %02X", ticks, um.frame,
				r == 0x4C and "KON" or "KOFF", r, value))
		end
	elseif r < 0x80 and (lo == 0x02 or lo == 0x03 or lo == 0x04) then
		um.out(LOG, string.format("%d %d %s %02X %02X", ticks, um.frame,
			lo == 0x04 and "SRCN" or "PIT", r, value))
	end
end, emu.callbackType.write, 0xF3, 0xF3, SPC, SMEM)

-- The sound code runs with DB = $1D (9D:80E6 LDA #$1D; PHA; PLB), so its
-- port writes are to $1D:2140, and Mesen matches the full 24-bit address:
-- a callback on $00:2140 never fires. Uploads (9D:8008) write here too,
-- 25-33k lines each.
emu.addMemoryCallback(function(addr, value)
	um.out(LOG, string.format("%d %d CPU %04X %02X  ports %02X %02X %02X", ticks, um.frame,
		addr, value, um.b8(0x2141), um.b8(0x2142), um.b8(0x2143)))
end, emu.callbackType.write, 0x1D2140, 0x1D2140, emu.cpuType.snes, emu.memType.snesMemory)

um.on_frame(function(f)
	if f == DUMP then
		local name = string.format("audio/spc_ram_f%05d.hex", f)
		for a = 0, 0xFFFF, 32 do
			um.out(name, string.format("%04X %s", a, um.hex(a, 32, emu.memType.spcRam)))
		end
	end
	if f >= STOPF then um.stop(0) end
end)
