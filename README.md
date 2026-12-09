# Loopy Umihara

[![Part of Sticker Shock](docs/badge-event.svg)](https://loopystickershock.com/)

A port of **Umihara Kawase** (Super Famicom, 1994) to the Casio Loopy: the
whole game, from the title and its demos through the fields to the ending
and the credits, with the REPLAY menus that keep your tries in the
cartridge's battery RAM.

The ROM this builds runs the Super Famicom game's own 65816 code,
translated to C ahead of time (`tools/recomp65816.py`, some 32,600
instructions) and compiled for the Loopy's SH-1, over a copy of the SNES's
work RAM kept exactly as the original keeps it. The picture is rebuilt on
the Loopy's video chip from the same tables the game hands the SNES's PPU
each frame (`platform/lp_snesvid.c`), and the music and effects from the
commands it sends its sound driver, played on the Loopy's synth. On the
host, the port's picture is compared with a reference SNES renderer frame
by frame and is identical on every frame of the demos and of 45,000 game
frames of a TASVideos movie's run through the whole game; its work RAM is
compared with the original's running in Mesen.

![Umihara swinging on her line](docs/gameplay.png) ![The pause screen at the start of Field 0, with the port's controls list](docs/pause.png)

Nothing from the game is in this repository but the two screenshots in
`docs/`: no code, art, levels, music or tables. Everything is extracted
at build time from a ROM image you supply.

## What is different

The Loopy cannot do a frame of play in one TV field, has no sampled sound
and no Select button, so:

- **Uneven pace.** A game frame takes as long as its work and its picture
  goes up at the next vertical blank: about 50 game frames a second in
  play on the console, each shown for one field or two, where the SNES
  shows 60. `PIPELINE=0` builds the even-paced alternative, about 34 a
  second.
- **Synth sound.** The SNES's 28 sampled instruments become the synth's
  presets, the music on three channels by role and the effects on one. The
  synth has no volume, pan or echo, so the pause thins the music out
  instead of quietening it.
- **A steady water line.** The SNES draws the wave row on the water's
  surface every other frame, which flickers at 30 Hz, and darkens
  everything below it; the port draws the row every frame and leaves the
  water undarkened.
- **The pause screen.** It lists the controls, A while paused moves the
  HUD (as on the SNES, to the screen's edges, or hidden), and D opens the
  REPLAY menu (the SNES's Select). The REPLAY menus are in English.

[DIFFERENCES.md](DIFFERENCES.md) lists every difference, each with the
original's routine and the reason.

## What you need

- Your own dump of **Umihara Kawase (Japan)** for the Super Famicom. The
  build checks the image by SHA-1 and reads nothing else:

  | Image | SHA-1 |
  |---|---|
  | Umihara Kawase (Japan).sfc | `c4da5c1aaf998f0c7114adff0436246728a2139e` |

  The image is 1,048,576 bytes; a dump with a 512-byte copier header is
  accepted too, the header stripped. Put it in `../resources` (beside this
  repository), or point `UM_SNES_DIR` at the directory that holds it. Any
  file name will do: the build looks at every `.sfc`, `.smc`, `.bin` and
  `.rom` file there and takes the one whose SHA-1 it knows.
- Linux or WSL2 with GNU make, Python 3.11+ (3.8-3.10 with `tomli`), rsync
  and a native C compiler (`cc`; `scripts/check.sh` builds the host tests
  with it under the address and undefined-behaviour sanitisers). On
  Windows, clone and build from a WSL2 shell.
- The [Wonderful Toolchain](https://wonderful.asie.pl/)'s `sh-elf-gcc`;
  `scripts/setup-toolchain.sh` installs it. The build finds it in
  `/opt/wonderful` or `~/wonderful`.

## Building

    scripts/build.sh

produces

- `LoopyUmihara.bin`: native big-endian, for LoopyMSE and the Floopy Drive
- `LoopyUmihara-byteswapped.bin`: each 16-bit word swapped, for MAME
- `LoopyUmihara.elf`: the same with DWARF, for debugging

and, as a release build (no arguments), files the two ROMs under
`release/` by the [No-Intro](https://wiki.no-intro.org/index.php?title=Naming_Convention)
convention, the version taken from the newest `v*` tag:

- `release/Umihara Kawase (Japan) (v1.0) (Aftermarket) (Unl).bin`
- `release/LittleEndian-for-MAME/`, the same name, byteswapped

A build with any switch is a test build and leaves `release/` alone. In a
copy downloaded as a zip from GitHub the version comes from
`tools/um_version_archive.txt`, which GitHub fills in.

The first build translates the game's code from your ROM; later builds
are incremental. Arguments go on to make (`scripts/build.sh PIPELINE=0`).
A tree on a Windows drive (`/mnt/...`) is built from a copy in
`~/.cache/loopy-umihara-build`, because compiling on the Windows drive is
slow; the ROMs are copied back.

| Switch | Default | What it does |
|---|---|---|
| `PIPELINE` | `1` | A game frame's picture goes up at the next vertical blank while the next frame runs; `0` shows every frame for whole fields, evenly but at about two-thirds of the speed. |
| `CARTWAIT` | `1` | The cartridge at one wait state instead of the BIOS's two, which takes about a quarter off the game's code. Floopy Drives from two manufacturing batches handle it; `2` keeps the BIOS's setting for a cartridge that cannot keep up (`platform/lp_wcr3.c`). |
| `WCR3TEST` | `0` | `1` tests the cartridge at one wait state before the game and keeps it only if it passes. |
| `AUTOPILOT` | `0` | `1` with `AUTOPILOT_INPUT=FILE` plays an input schedule (the format of `test/input/`) by itself, one pad word a game frame, on the console as in LoopyMSE. |

`scripts/check.sh` runs everything that must pass before a commit: the
host selftests under the sanitisers, the ROM identification, the goldens
and the tree guard. `scripts/verify.sh` is the longer proof: it compares
the picture with the reference renderer (`src/snes/ppu_render.c`) and
the boot with Mesen's trace of the original. `scripts/setup-hooks.sh`
installs the pre-commit guard that keeps ROM-derived bytes and screenshots
(all but the two in `docs/`) out of the repository.

## Playing

Write the ROM in `release/` to a Floopy Drive, or open it in
[LoopyMSE](https://github.com/PSI-Rockin/LoopyMSE) (LoopyMSE and the
Loopy BIOS images it needs are not part of this repository; put the
emulator in `emu/` beside this repository or set `LOOPYMSE_PATH`, then
`scripts/run-emu.sh LoopyUmihara.bin`). For MAME, take the copy in
`release/LittleEndian-for-MAME/`. Saved replays go to the cartridge's
battery RAM; the ROM's header declares 8 KB of it.

| Loopy | In play |
|---|---|
| D-pad | walk, climb, crouch; aim the cast; reel the line in and out |
| B or C | cast; hold to keep the lure out or hooked |
| A or D | jump |
| L / R | look left / right |
| Start | pause |
| A, while paused | the HUD: as on the SNES, at the screen's edges, hidden |
| D, while paused | the REPLAY menu: save the try you are on (or end a replay you are watching) |

On the title any of A, B, C and D takes the menu item. In the REPLAY
menus (the title's REPLAY, and D while paused) A or D confirms and B or C
cancels; erasing a file asks for Start.

## The rules of this port

- **The port is driven by the original's code.** Every behaviour, timing
  and table comes from the 65816 or SPC700 code or the data it reads, and
  is cited where it is used (`BB:AAAA`, the SNES address). Emulators
  (Mesen, BizHawk) only ever verify a result taken from the ROM, or show
  where in it to look; a value that can only be measured is not ported.
- **Proof, not appearance.** The host build runs the original's demos and
  recorded play through the port and compares every frame: its picture
  with the reference renderer's, its work RAM with a trace of the original
  in Mesen. The first differing frame and address is the bug report
  ([docs/methodology.md](docs/methodology.md)).
- **Every deviation is declared** in [DIFFERENCES.md](DIFFERENCES.md),
  each one decided with the project's owner.
- **How it is built**: [docs/port-design.md](docs/port-design.md); how
  the picture is drawn: [docs/video-design.md](docs/video-design.md); the
  sound: [docs/audio-port.md](docs/audio-port.md).

## Layout

    boot/       SH-1 startup and vector table (loopy-homebrew-template)
    include/    Loopy hardware and BIOS headers
    platform/   the Loopy backend: video, input, clock, save, sound glue
    platform/lps/   the sound library: MIDI driver, sequencer, effects
    src/snes/   the translated game's runtime: run loop, interpreter, I/O,
                the reference renderer, the hand-written routines
    src/um_gen/ generated from your ROM at build time; never committed
    host/       native harness for the core (sanitisers, picture checks)
    tools/      the translator, ROM identification, extractors, linker scripts
    assets/     hand-made inputs only (the instrument map)
    bizhawk/, mesen/   Lua scripts that trace and probe the original
    test/       goldens: hashes only, and input schedules
    docs/       how the original works and how the port carries it over
    scripts/    build, check, verify, emulator run, hooks

## Licence

GPL-2.0-or-later; see [LICENSE](LICENSE) and [NOTICE.md](NOTICE.md) for the
third-party parts: the start-up code and hardware headers are Kasami's
loopy-homebrew-template (zlib), and the music driver's note tracking is
adapted from LoopyDOOM (GPL). Umihara Kawase was originally developed and
published by TNN in 1994; its current rights holder is unknown. This
project is not affiliated with or endorsed by the game's rights holders,
Nintendo or Casio.
