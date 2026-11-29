-- Umihara Kawase for the Casio Loopy
-- Copyright (C) 2026 Derek Quenneville
-- SPDX-License-Identifier: GPL-2.0-or-later
--
-- umlib.lua: helpers for verification scripts run against the SNES original
-- in Mesen 2 (tools/mesen_run.py prepends this file to the script).
--
-- Mesen's sandbox has no io/os, so output goes to stdout as tagged lines
-- that mesen_run.py turns into files under ../ref and ../screenshots.
-- Nothing produced here is a source of values for the port; it verifies
-- values that came from the ROM's code (docs/methodology.md).

um = {}

local WRAM = emu.memType.snesWorkRam
local BUS = emu.memType.snesMemory

function um.r8(addr) return emu.read(addr, WRAM) end
function um.r16(addr) return emu.read(addr, WRAM) | (emu.read(addr + 1, WRAM) << 8) end
function um.b8(addr) return emu.read(addr, BUS) end
function um.b16(addr) return emu.read(addr, BUS) | (emu.read(addr + 1, BUS) << 8) end

function um.hex(addr, n, mem)
	local t = {}
	for i = 0, n - 1 do
		t[#t + 1] = string.format("%02X", emu.read(addr + i, mem or WRAM))
	end
	return table.concat(t, " ")
end

-- Append a line to ../ref/<path>.
function um.out(path, text)
	print("@@OUT " .. path .. "\t" .. text)
end

local B64 = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/"

local function base64(s)
	local out = {}
	local n = #s
	for i = 1, n, 3 do
		local a, b, c = s:byte(i, i + 2)
		local v = (a << 16) | ((b or 0) << 8) | (c or 0)
		local c1 = (v >> 18) & 63
		local c2 = (v >> 12) & 63
		local c3 = (v >> 6) & 63
		local c4 = v & 63
		out[#out + 1] = B64:sub(c1 + 1, c1 + 1) .. B64:sub(c2 + 1, c2 + 1)
			.. (b and B64:sub(c3 + 1, c3 + 1) or "=")
			.. (c and B64:sub(c4 + 1, c4 + 1) or "=")
	end
	return table.concat(out)
end

um.base64 = base64

-- Inverse of base64, for save states handed between run segments
-- (tools/mesen_run.py --define-file).
local B64INV = {}
for i = 1, #B64 do B64INV[B64:byte(i)] = i - 1 end
function um.unbase64(s)
	local out, n = {}, 0
	for i = 1, #s, 4 do
		local a, b, c, d = s:byte(i, i + 3)
		local v = (B64INV[a] << 18) | (B64INV[b] << 12) | ((B64INV[c] or 0) << 6) | (B64INV[d] or 0)
		n = n + 1; out[n] = string.char((v >> 16) & 255)
		if c ~= 61 then n = n + 1; out[n] = string.char((v >> 8) & 255) end
		if d ~= 61 then n = n + 1; out[n] = string.char(v & 255) end
	end
	return table.concat(out)
end

-- Save the current frame to ../screenshots/<path> (PNG).
function um.shot(path)
	print("@@PNG " .. path .. "\t" .. base64(emu.takeScreenshot()))
end

um.frame = 0
local frame_fns = {}
emu.addEventCallback(function()
	um.frame = um.frame + 1
	for _, fn in ipairs(frame_fns) do fn(um.frame) end
end, emu.eventType.endFrame)

-- fn(frame) after every emulated frame (1-based count since power-on).
function um.on_frame(fn) frame_fns[#frame_fns + 1] = fn end

-- Pad schedule: um.pad(port, fn) where fn(frame) returns a Mesen input table
-- ({a=true, start=true, ...}) or nil for no buttons. Applied when the game
-- polls input.
local pad_fns = {}
emu.addEventCallback(function()
	for port, fn in pairs(pad_fns) do
		local t = fn(um.frame + 1)
		if t then emu.setInput(t, port) end
	end
end, emu.eventType.inputPolled)
function um.pad(port, fn) pad_fns[port] = fn end

function um.stop(code)
	print("@@END " .. tostring(code or 0))
	emu.stop(code or 0)
end
