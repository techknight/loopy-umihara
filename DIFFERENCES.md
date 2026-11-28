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
| 4 | Sprites on a crowded line | The PPU draws up to 32 sprites and 34 8-pixel slivers a line | The Loopy fetches about 128 sprite pixels a line; past that the hardware leaves out the sprites later in its order on that line. The demos reach 136-168 on some lines (nothing seen missing on the console, 2026-11-22); the credits reach 144-160 on 900 of their first 2402 frames, not yet seen on the console | Owner's decision V2 (a), 2026-11-22: the hardware's own drop; alternating the dropped sprites (a 30 Hz flicker) or drawing the credits into a bitmap remain if the credits lose letters | OAM built and sent `80:81C6-81E4`, rotation `80:9066-906D`; `docs/video-design.md` sections 5, 10 |
| 5 | Field `$06` | 10 high-priority cells in BG palette 2, a fifth palette among the field's high cells | Those 10 cells are drawn on the low field layer, in their own colours, so a sprite passing over them is drawn in front of them instead of behind | The Loopy's high field layer takes four palettes. Owner's decision V3, 2026-11-22 (recolouring them would be wrong everywhere instead) | field cell map `80:AFB0`; `platform/lp_snesvid.c` `HiSlot`, counted in `lp_sv_stats.bg1_hi_low` |
| 6 | Which sprites a crowded line keeps | OAM priority rotation decides which sprites a full line drops | The priority-2 sprites take the line's budget before the priority-3 engine with the player, so on an over-budget line the player can lose pixels first | Owner's decision V5, 2026-11-22: the other order would draw the player over the HUD, under which sprites lie in 17-43% of frames | rotation `80:9066-906D`; `docs/video-design.md` section 11 |
| 7 | Music and effects sound | 28 BRR samples on 8 DSP voices, with ADSR, volume and velocity, fades, pan, echo, vibrato, tremolo and portamento | The uPD937 synth's presets on 3 music channels by role (bass and accompaniment on program 1, the melody lines on 90, drums on the kit) and 1 effect channel; bass an octave up; pitches to the semitone; no volume, pan or echo, so a fade is a thinning of the notes; doubled unisons sound once; glides and vibrato not reproduced | The Loopy's synth plays MIDI notes on fixed presets. Owner's decisions A1-A3, 2026-11-22 (heard on the console: every instrument fine) | driver upload `9D:8000`, commands `9D:8004`; `docs/audio-port.md`, `assets/audio/instruments.toml` |
| 8 | Pause music | The pause halves the music's volume over 5 steps and the resume restores it | The music thins out while paused: a note that would start on a channel already sounding one is left out (about 27-55% of a song's notes), so chords and doubled lines drop while the melody and drums go on | No volume on the synth. Owner's decision A4, 2026-11-22 | pause `80:EAE1`, resume `80:EB2D` (command 4, parameters 4/5); `LPS_MusicThin` |
| 9 | STEREO / MONAURAL | The title's option sets the driver's pan mode | The option works in the game exactly as on the SNES, but the sound is the same either way: the Loopy's driver does not pan | Owner's decision A7, 2026-11-22 | `80:EDBA`, toggled at `80:EFC4` |
| 10 | The title's menu buttons | Start or A takes the menu item; B and X do nothing there | B and X (the Loopy's A and D) take it too, so every face button does; on the title's menu only, not the replay or pause menus | Owner's request, 2026-11-28 | menu `80:EF41`, its test `BIT #$1080` at `80:EFA2` on the new presses `$0244`; `src/snes/hand.c` `um_hand_00EF41` |
| 11 | The controls on the title | Nothing left of the menu | Left of the menu, in the game's own font and the menu's colours: `CONTROLS`, then `D-PAD:MOVE`, `B/C:CAST`, `A/D:JUMP`, `START+R:UI` (the font has capitals only, its long dash for the hyphen, and a '+' drawn in its style) | Owner's request, 2026-11-28 | menu `80:EF41`, font `9B:C223`; `platform/lp_snesvid.c` "the controls" |
| 12 | The HUD's place | The lives, score and time on lines 64-79 and the high score on 144-151, in play's HDMA head | Start+R steps it: as the SNES; at the screen's edges inside the safe area (score and time on lines 16-23, the lives under them on 24-31, the high score on 208-215); hidden. The wave row stays. Kept until power-off | Owner's request, 2026-11-28 | HDMA channel 6 head `80:E5A3`, BG3 rows 12-13 and 15; `platform/lp_snesvid.c` `HudMove` |
| 13 | Start | The game acts on Start's press (pause, `80:EAB8-EAC3`; the title; ending a demo) | Start acts on its release, so that Start+R can step the HUD; R does not reach the game while Start is down | The Start+R combination (row 12) | pad read `80:80FB`; `platform/lp_snespad.c` |

The picture is otherwise proved identical to the SNES frame by frame:
`umhost vidcmp` runs with the original's strobe (`UM_WAVE_STEADY=0`, its
default) and is exact on every frame compared, the demos' and all 45000
game frames of TASVideos movie 2823M's real play alike (since 2026-11-17:
sprite palettes beyond the Loopy's four an engine are placed without
changing a pixel, decision V7, `docs/video-design.md`; since 2026-11-22
the reference does the SNES's colour math, which the game uses on one
screen, the one after the credits and after a game over, `82:DC3A`: a
disc of light that the port draws into its BG2 bitmap, decision V4). With the cartridge's steady
wave row the same runs differ on 1126 of 3000 frames — the odd frames of
play, where the SNES shows no wave row — and 99.713% of pixels still match,
the difference being that one band.

Not listed because not yet seen in the port (decided 2026-11-22: accept,
and list them if a screen shows them): layering the Loopy mapping cannot
express: OBJ priority 0/1, BG2 high-priority tiles and BG3 low-priority
tiles (decision V6; none in the demos or the movie's 45000 frames, counted
in `lp_sv_stats`).

Still to be decided with the project owner: effects over music (A5: on
the SNES an effect silences the music voices it borrows; the port keeps
the music whole) and the kit keys for the noises and drums (A6),
`docs/audio-port.md`.

One choice made to match the SNES as heard in Mesen rather than the code's
intent (decision A8, 2026-11-22): back at the title after a song, the fade
the game sends (`80:EC16` → `80:8907`) right after the stereo command
(`80:EC10`) reaches the SNES's driver too soon to be seen, so the title
song starts at once; the port drops a command 4 that follows another in the
same frame (`src/snes/apu.c`, docs/audio.md "Open questions").
