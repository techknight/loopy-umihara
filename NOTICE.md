# Notices

## Umihara Kawase

Umihara Kawase is the property of its respective rights holders. This
repository contains no data from the original game. The build extracts what
it needs from a ROM image the user supplies.

## Casio Loopy homebrew template

`boot/`, `include/` and `tools/{loopy.ld,address_loopy.ld,address_sh7021.ld,fixrom.py}`
derive from Kasami's loopy-homebrew-template.

## Sound driver

`platform/lps/` (and `tools/sound/`) is the loopy-soundlib MIDI driver for the
Loopy's NEC uPD937 synthesiser, copied from LoopyPrince (2026-09-14 revision).
Its sounding-note tracking derives from LoopyDOOM's `i_music_loopy.c`.

## Platform backend

`platform/lp_*.c` derive from the LoopyShanghai and LoopyPuzzleBobble ports.
