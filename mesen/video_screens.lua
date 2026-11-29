-- Umihara Kawase for the Casio Loopy
-- Copyright (C) 2026 Derek Quenneville
-- SPDX-License-Identifier: GPL-2.0-or-later
--
-- video_screens.lua: PPU state and screenshots of the non-play screens for
-- docs/video-design.md. Verification only (docs/methodology.md).
--
-- From power-on with no input: boot screen (82:D9BD), title (80:EBC6), the
-- attract demo's pre-play sequence (82:CAA4) and play. When the demo's play
-- returns (80:88E4, see below) the script steers into the ROM's own paths:
--   MODE=gameover  continue at 80:85B8 (STZ $025A; JSL 82:DC3A game over);
--   MODE=ending    continue at 80:8618, the branch 80:85DF takes when the
--                  field record's exit byte is $FF (no next field).
-- Output: ref/video/screens_<mode>.txt (state every 10 frames: PPU mode,
-- layers, colour math, brightness, HDMA channels, BG scroll; WRAM $0201),
-- screenshots/video/screens_<mode>/fNNNNN.png every 30 frames (every 10
-- for 600 frames after the steer).

local MODE = MODE or "gameover"
local WRAM = emu.memType.snesWorkRam
local BUS = emu.memType.snesMemory
local OUTF = "video/screens_" .. MODE .. ".txt"
local steered = nil

-- 80:88E4 is the RTS of 80:88B2 after the attract play (80:86FC) returns.
-- The two-byte return address on the stack (S+1 low, S+2 high, bank $80)
-- is replaced so the RTS continues at a branch target of the top-level
-- loop at the same stack depth: $85B7 -> 80:85B8 (STZ $025A, JSL 82:DC3A
-- game over, JMP 80:84FC) or $8617 -> 80:8618 (no next field).
emu.addMemoryCallback(function()
	if steered then return end
	steered = um.frame + 1
	local sp = emu.getState()["cpu.sp"]
	local old = um.r8(sp + 1) | (um.r8(sp + 2) << 8)
	local ret = (MODE == "gameover") and 0x85B7 or 0x8617
	emu.write(sp + 1, ret & 0xFF, WRAM)
	emu.write(sp + 2, ret >> 8, WRAM)
	um.out(OUTF, string.format("# steered %s at frame %d (80:88E4 RTS, S=%04X, return %04X -> %04X)", MODE, steered, sp, old, ret))
end, emu.callbackType.exec, 0x8088E4, 0x8088E4, emu.cpuType.snes, BUS)

emu.addMemoryCallback(function()
	um.out(OUTF, string.format("# 82:DC3A (game over) entered at frame %d", um.frame + 1))
end, emu.callbackType.exec, 0x82DC3A, 0x82DC3A, emu.cpuType.snes, BUS)
emu.addMemoryCallback(function()
	um.out(OUTF, string.format("# 80:8618 (no next field) entered at frame %d", um.frame + 1))
end, emu.callbackType.exec, 0x808618, 0x808618, emu.cpuType.snes, BUS)
local keys = {"ppu.bgMode", "ppu.mode1Bg3Priority", "ppu.mainScreenLayers", "ppu.subScreenLayers",
	"ppu.colorMathEnabled", "ppu.colorMathAddSubscreen", "ppu.colorMathSubtractMode",
	"ppu.colorMathHalveResult", "ppu.fixedColor", "ppu.screenBrightness", "ppu.forcedBlank",
	"ppu.oamMode", "dmaController.hdmaChannels", "internalRegisters.verticalTimer",
	"internalRegisters.enableVerticalIrq"}

um.on_frame(function(f)
	local s = emu.getState()
	if f % 10 == 0 then
		local t = {string.format("frame=%d", f)}
		for _, k in ipairs(keys) do t[#t + 1] = k:gsub("^.-%.", "") .. "=" .. tostring(s[k]) end
		for l = 0, 2 do
			t[#t + 1] = string.format("bg%d=%s/%s,%s/%s,%s", l + 1, tostring(s[string.format("ppu.layers[%d].tilemapAddress", l)]),
				tostring(s[string.format("ppu.layers[%d].chrAddress", l)]), tostring(s[string.format("ppu.layers[%d].hscroll", l)]),
				tostring(s[string.format("ppu.layers[%d].vscroll", l)]), tostring(s[string.format("ppu.layers[%d].largeTiles", l)]))
		end
		t[#t + 1] = string.format("w0201=%02X w0202=%04X w0204=%04X w025B=%02X w021C=%02X", um.r8(0x201), um.r16(0x202),
			um.r16(0x204), um.r8(0x25B), um.r8(0x21C))
		um.out(OUTF, table.concat(t, " "))
	end
	if steered then
		-- OAM as displayed, every frame after the steer (sprite budget of
		-- the ending's credits / the game-over screen)
		um.out("video/screens_" .. MODE .. "_oam.txt", string.format("O %d %d %s", f, s["ppu.mainScreenLayers"],
			um.hex(0, 544, emu.memType.snesSpriteRam):gsub(" ", "")))
	end
	local every = (steered and f - steered < 600) and 10 or 30
	if f % every == 0 then um.shot(string.format("video/screens_%s/f%05d.png", MODE, f)) end
	if steered and f - steered > 2400 then um.stop(0) end
	if f > 12000 then um.stop(1) end
end)
