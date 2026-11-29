-- Umihara Kawase for the Casio Loopy
-- Copyright (C) 2026 Derek Quenneville
-- SPDX-License-Identifier: GPL-2.0-or-later
--
-- movie_log.lua: run in BizHawk while it plays a published SNES movie of the
-- original. Logs, for every emulator frame: the frame count, whether BizHawk
-- counted it as lag (the game read no pad), the pad word the game built
-- ($0240 after the frame), the field ($025B), the state flags ($0202) and
-- the NMI counter ($0200). tools/tas_bizlog.py turns the frames that are not
-- lag into a per-game-frame input schedule for Mesen (mesen/wram_trace.lua
-- INPUT, tools/mesen_segments.py) and the port (umhost UM_INPUT): the game
-- logic depends only on the pad word of each game frame, so the schedule
-- replays the movie exactly although Mesen lags on other frames than the
-- movie's emulator (the SPC700 handshakes; docs/port-design.md "A published
-- movie as a reference").
--
-- Verification tooling only, like the rest of bizhawk/ (umlib.lua); the
-- movie and the log stay outside the repository.
--
-- Used with BizHawk 1.9.1, the version movie 2823M was made on. 1.9.1 has
-- no --lua option: start it with --movie=<bk2> <rom> and load this script
-- through a Lua session (a .luases file with the line "1 <path to this
-- file>"), autoloaded by config.ini "RecentLuaSession" { "recentlist":
-- [<session>], "AutoLoad": true }; the "RecentLua" autoload does not run a
-- script at start-up in that version. UM_BIZ_OUT (as umlib.lua) is the
-- folder for the log; LAST is the movie's length plus a margin.

local OUT = (os.getenv("UM_BIZ_OUT") or "G:/LoopyUmihara/ref/") .. "tas/2823M/bizhawk_log.txt"
local LAST = 42356 + 120

local out = io.open(OUT, "w")
out:write("# frame lag pad0240 field flags0202 nmi0200\n")
while true do
	emu.frameadvance()
	local f = emu.framecount()
	local lag = emu.islagged() and 1 or 0
	out:write(string.format("%d %d %04X %02X %04X %02X\n", f, lag,
		mainmemory.read_u16_le(0x240), mainmemory.read_u8(0x25B),
		mainmemory.read_u16_le(0x202), mainmemory.read_u8(0x200)))
	if f % 600 == 0 then out:flush() end
	if f >= LAST then
		out:write("# done\n")
		out:close()
		client.pause()
		break
	end
end
