# Umihara Kawase for the Casio Loopy

A port of Umihara Kawase (Super Famicom, 1994) to the Casio Loopy, rebuilt
from reverse engineering of the original ROM. Work in progress (Phase 0:
bring-up).

**This repository contains no data from the original game.** The build
extracts everything it needs from your own ROM image.

## What you need

- Your dump of **Umihara Kawase (Japan)**, 1,048,576 bytes
  (SHA-1 `c4da5c1aaf998f0c7114adff0436246728a2139e`; a 512-byte copier header
  is accepted and stripped). Put it in `../resources/` beside this repository,
  or set `UM_SNES_DIR` to its folder. It is identified by hash, not name.
- Linux or WSL2 with `make`, `python3` (3.11+) and `rsync`.
- The Wonderful Toolchain's SH cross-compiler: `scripts/setup-toolchain.sh`.

## Building

    scripts/build.sh

Produces `LoopyUmihara.bin` (LoopyMSE, Floopy Drive) and
`LoopyUmihara-byteswapped.bin`.

The Loopy cannot do every frame of play in one TV field, as the SNES does,
so a game frame takes as long as its work and its picture goes up in the
next vertical blank: about 50 game frames a second in play on the console,
each shown for one field or two. `scripts/build.sh PIPELINE=0` builds the
even-paced version instead, every frame shown for whole fields (usually
two, so about 34 a second in play).

The ROM runs the cartridge at one wait state instead of the BIOS's two,
which takes about a quarter off the game's own code. Floopy Drives from two
manufacturing batches handle it. A cartridge that cannot keep up would
misread the ROM; build for it with `scripts/build.sh CARTWAIT=2`, which
keeps the BIOS's setting (`platform/lp_wcr3.c` has the details, and
`WCR3TEST=1` builds the test that checks a cartridge).

## Playing

| Loopy | In play |
|---|---|
| D-pad | walk, climb, crouch; aim the cast; reel the line in and out |
| B or C | cast; hold to keep the lure out or hooked |
| A or D | jump |
| L / R | look left / right |
| Start | pause |
| A, while paused | the HUD: as on the SNES, at the screen's top and bottom, hidden |
| D, while paused | the REPLAY menu: save the try you are on (or end a replay you are watching) |

On the title any of A, B, C and D takes the menu item; the pause screen
lists the controls. In the REPLAY menus (the title's REPLAY, and D while
paused) A or D confirms and B or C cancels; erasing a file asks for Start.
Saved replays stay in the cartridge's save RAM. `DIFFERENCES.md` lists
these against the SNES.

## Checking

    scripts/check.sh             # host selftests, ROM identification, tree guard
    scripts/setup-hooks.sh       # once: the pre-commit guard

## Layout

| Path | What |
|------|------|
| `boot/`, `include/` | SH-1 startup, vectors, Loopy headers (Kasami's template) |
| `platform/` | Casio Loopy backend: video, clock, input, sound glue |
| `platform/lps/` | MIDI driver for the Loopy's uPD937 synth |
| `src/` | hardware-free game core (also built natively by `Makefile.host`) |
| `host/` | native test harness |
| `tools/` | ROM identification, disassemblers, extractors |
| `bizhawk/` | Lua scripts that verify results against the original |
| `docs/` | reverse-engineering notes; `methodology.md` first |
| `DIFFERENCES.md` | every deliberate difference from the original |

See `NOTICE.md` for credits.
