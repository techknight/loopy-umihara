# Notices and attribution

This port is licensed **GPL-2.0-or-later**; the full text is in `LICENSE`.

Nothing from Umihara Kawase -- code, art, levels, tables, music or sound --
is in this repository but the two screenshots in `docs/` (`gameplay.png`
and `pause.png`, captures of this port running). Everything else is
extracted at build time from a Super Famicom ROM image the user supplies
(see README.md).

## Umihara Kawase

Umihara Kawase was originally developed and published by TNN for the
Super Famicom in 1994; its current rights holder is unknown. Super Famicom
is a trademark of Nintendo. This project is not affiliated with or
endorsed by the game's rights holders, Nintendo or Casio.

## Third-party code

| Path | Origin | Licence |
|---|---|---|
| `boot/`, `include/`, `tools/*.ld`, `tools/fixrom.py`, `platform/serial.c` | [Kasami's loopy-homebrew-template](https://github.com/kasamikona/loopy-homebrew-template). Altered for this port: `boot/crt0.c` and `tools/loopy.ld` (the CPU's on-chip RAM, the SNES work RAM's place, the hand-written sprite builder's section), `boot/vectors.c` (the clock interrupt), `include/loopy/vdp.h` and `platform/serial.c` (each says how in its header); the rest as the template has them | zlib (notice in `LICENSE-loopy-template.txt`); alterations GPL-2.0-or-later |
| `platform/lps/`, `tools/sound/` | loopy-soundlib, the MIDI driver for the Loopy's NEC uPD937 synthesiser, copied from LoopyPrince (2026-09-14 revision) | GPL-2.0-or-later (each file's notice) |
| the sounding-note tracking in `platform/lps/` | adapted from [LoopyDOOM](https://github.com/ThroatyMumbo/LoopyDOOM)'s `platform/i_music_loopy.c` | GPL-2.0-or-later |

The platform backend (`platform/lp_*`) began as LoopyShanghai's and
LoopyPuzzleBobble's, by the same author. Everything else is this port's
own work, GPL-2.0-or-later.

The Casio Loopy BIOS and the uPD937 sample ROM are proprietary and are
never vendored or redistributed. The emulators used for verification
(LoopyMSE, Mesen, BizHawk) are separate projects with their own licences
and are not part of this repository, and neither is the TASVideos movie
the longest checks replay: its input is its author's work.
