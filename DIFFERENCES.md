# Differences from the SNES original

Every deliberate way this port differs from Umihara Kawase on the Super
Famicom. Anything not listed here is meant to behave exactly as the original,
and a difference that is not listed is a bug.

Each entry names what the original does (with the routine or data it comes
from, as `BB:AAAA`), what the port does instead, and why.

| # | Area | Original | Port | Reason | ROM reference |
|---|------|----------|------|--------|---------------|
| 1 | Controls | SNES pad: B jump, A cast (Y = A, X = B), L/R pan, Start; Select unused | Loopy A = SNES B, B = A, C = Y, D = X, L/R, Start (owner kept it after playing on the console, 2026-11-22) | different pad | kernel read `80:80FB`, uses `docs/physics.md` "Pad bits" |
| 2 | Water surface | The wave row on the water's surface is drawn only on even frames, so it strobes at 30 Hz; below the water line `$2100` alternates 8/10, darkening it | The wave row is drawn every frame, so the surface line is simply visible; nothing below the water line is darkened. That includes the ending, where the original keeps darkening below the last water line through the credits (the IRQ line stops moving when `80:E65C` stops being called, `80:8649-8656`) | Owner's decision V1 (2026-09-16): the strobe reads as a half-transparent band rather than as water, and the Loopy has no master brightness to darken with — its overlay blend carries the layer priorities and excludes colour math, and mid-frame palette writes glitch on hardware | `80:E65C`, `80:E66A-E6E5`, IRQ `80:8433`; `platform/lp_snesvid.c` `lp_snesvid_wave_steady` |
| 3 | Frame pacing | The frame loop waits for the NMI's frame counter `$0200` to change, so a game frame takes one field (60 a second) and its picture shows for one field | A game frame takes as long as its work; the clock interrupt puts its picture up in the next vertical blank while the next frame already runs, so each picture shows for one field or two, unevenly. In play on the console about 1.2 fields a game frame (about 50 a second); the title and the credits at about one a field, as on the SNES. `PIPELINE=0` builds the even-paced alternative (whole fields a frame, about 34 a second in play) | The Loopy cannot do a frame of play in one field. Owner's decision V8 (2026-11-22, after playing both on the console): faster with uneven pacing over even at about half speed | frame loop `80:80E8`, wait `80:80EA-80F0`; `platform/lp_video.c` `LP_VideoQueue`, `platform/lp_clock.c` |

The picture is otherwise proved identical to the SNES frame by frame:
`umhost vidcmp` runs with the original's strobe (`UM_WAVE_STEADY=0`, its
default) and is exact on every frame compared, the demos' and all 45000
game frames of TASVideos movie 2823M's real play alike (since 2026-11-17:
sprite palettes beyond the Loopy's four an engine are placed without
changing a pixel, decision V7, `docs/video-design.md`). With the cartridge's steady
wave row the same runs differ on 1126 of 3000 frames — the odd frames of
play, where the SNES shows no wave row — and 99.713% of pixels still match,
the difference being that one band.

Candidates still to be decided with the project owner (not yet
differences): sprite overflow, field `$06` palette,
game-over spotlight (`docs/video-design.md` sections 10-11); layering the
Loopy mapping cannot express, which has not been seen so far: OBJ priority
0/1, BG2 high-priority tiles and BG3 low-priority tiles
(`platform/lp_snesvid.c`, counted in `lp_sv_stats`); instrument
mapping, dynamics, pan/echo, pitch motion, effects over music
(`docs/audio-port.md`).
