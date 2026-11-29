-- Umihara Kawase for the Casio Loopy
-- Copyright (C) 2026 Derek Quenneville
-- SPDX-License-Identifier: GPL-2.0-or-later
--
-- umlib.lua: shared helpers for the verification scripts (from
-- LoopyPuzzleBobble's pblib.lua).
--
-- Everything here is verification tooling run against the original; nothing
-- from bizhawk/ is part of the shipped build. Output (traces, dumps) goes to
-- ../ref beside the repository, screenshots to ../screenshots; neither is
-- ever committed.

local M = {}

M.OUT = os.getenv("UM_BIZ_OUT") or "G:/LoopyUmihara/ref/"
M.SHOTS = os.getenv("UM_BIZ_SHOTS") or "G:/LoopyUmihara/screenshots/snes/"

function M.wait(frames, buttons)
	for _ = 1, frames do
		if buttons then joypad.set(buttons, 1) end
		emu.frameadvance()
	end
end

function M.press(btn, hold)
	M.wait(hold or 2, { [btn] = true })
	-- Release for a couple of frames so consecutive presses register as
	-- distinct edges.
	M.wait(2, nil)
end

-- True if the core actually exposes a domain. BizHawk SILENTLY falls back
-- to the current domain (WRAM) for unknown names -- Snes9x has no CGRAM or
-- OAM domain, which quietly turned early palette dumps into WRAM copies.
function M.has_domain(name)
	local list = memory.getmemorydomainlist()
	local i = 0
	while list[i] ~= nil do
		if list[i] == name then return true end
		i = i + 1
	end
	return false
end

-- Dump an entire memory domain (or a range of it) to a binary file.
function M.dump(domain, path, addr, length)
	assert(M.has_domain(domain), "no such memory domain: " .. domain)
	addr = addr or 0
	length = length or memory.getmemorydomainsize(domain)
	local f = assert(io.open(path, "wb"))
	-- Read in 64 KB chunks; read_bytes_as_binary_string is the fast path.
	local off = 0
	while off < length do
		local n = math.min(0x10000, length - off)
		f:write(memory.read_bytes_as_binary_string(addr + off, n, domain))
		off = off + n
	end
	f:close()
	console.log(string.format("dumped %s[%X..%X) -> %s", domain, addr,
	                          addr + length, path))
end

-- Dump the full graphics state plus a screenshot. CGRAM and OAM exist only
-- on cores that expose them (BSNES); on Snes9x only VRAM/WRAM are real.
function M.dump_gfx_state(prefix)
	M.dump("VRAM", M.OUT .. prefix .. "_vram.bin")
	M.dump("WRAM", M.OUT .. prefix .. "_wram.bin")
	if M.has_domain("CGRAM") then
		M.dump("CGRAM", M.OUT .. prefix .. "_cgram.bin")
	end
	if M.has_domain("OAM") then
		M.dump("OAM", M.OUT .. prefix .. "_oam.bin")
	end
	client.screenshot(M.OUT .. prefix .. ".png")
end

function M.domains()
	for _, d in ipairs(memory.getmemorydomainlist()) do
		console.log(d .. " " .. memory.getmemorydomainsize(d))
	end
end

return M
