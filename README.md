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
