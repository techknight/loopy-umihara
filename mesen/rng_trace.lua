-- Umihara Kawase for the Casio Loopy
-- Copyright (C) 2026 Derek Quenneville
-- SPDX-License-Identifier: GPL-2.0-or-later
--
-- rng_trace.lua: log the random state $023E every frame from power-on for
-- STOP_FRAME frames (default 4000, through the title and into the demo),
-- for `umhost rng-check`, which checks src/um_rng.c against it.
-- Output: ref/rng_trace.txt

local MAXF = STOP_FRAME or 4000
um.out("rng_trace.txt", "# frame 023E")
um.on_frame(function(f)
	um.out("rng_trace.txt", string.format("%d %04X", f, um.r16(0x23E)))
	if f >= MAXF then um.stop(0) end
end)
