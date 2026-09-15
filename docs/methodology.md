# Methodology

## Every value comes from the ROM

Behaviour is taken from the original's code and data, never from observation.
Timing, animation, physics constants, collision rules, spawn positions, sound
cues: each is read out of the 65816 or SPC700 code, or out of the data that
code reads, and the routine is cited.

- In code comments, cite the routine or table as `BB:AAAA` (SNES address,
  bank:offset), e.g. `// 80:9A12 -- lure attach test`.
- In commit messages, cite the same addresses for any behaviour added or
  changed.
- In `docs/*.md`, every claim about the original carries its address.
  `tools/cited.py` reports which disassembled routines no document cites.

Emulators (BizHawk, Mesen) are used to **verify** a result that already came
from the ROM, or to find where in the ROM to look. A value that can only be
measured, not traced to code or data, is not implemented; it is raised as an
open question instead.

## Nothing from the ROM is committed

The repository holds code, tools, documentation and hashes. Assets and tables
are generated at build time from the user's own ROM image, identified by
SHA-1 (`tools/sfc.py`). Generated files carry a stamp the pre-commit hook
refuses; ROM images, dumps, listings, screenshots and traces are refused by
name. Reference traces and dumps live outside the repository.

## Proof, not appearance

- **Physics and game logic:** the host build replays the original's demo
  input through the ported core and compares every frame's state with a
  trace of the original. The first differing frame, field and value is the
  bug report.
- **Cartridge build:** the same replay on the Loopy emits a hash chain that
  must equal the host's.
- **Graphics:** frame-matched screenshots of the port and the original are
  compared pixel for pixel.
- **Audio:** the conversion is checked against a model of the Loopy sound
  driver so no note-off can be dropped.

## Differences are decisions

Anything the Loopy cannot reproduce is decided with the project owner and
recorded in `DIFFERENCES.md` with the original's reference.
