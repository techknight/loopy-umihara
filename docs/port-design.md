# Port design

How the original's behaviour is carried over. The goal is that the port
cannot differ from the original except where `DIFFERENCES.md` says so, and
that any difference is found by a tool rather than noticed.

## The game core is a transliteration

Game logic is ported routine by routine from the 65816 code into C in
`src/`, one C function per original routine, named `um_XXXXXX` or given a
descriptive name with the address in its header comment. The C keeps the
original's arithmetic exactly: byte and word widths, wraparound, carries
that the code relies on, signed/unsigned treatment, table lookups. Where
the original relies on a flag after a routine returns (carry as a result,
as in `80:8840`), the C returns it.

**State lives where the original keeps it.** The core's state is a byte
array mirroring SNES work RAM, `um_wram[0x20000]` (`$7E:0000-$7F:FFFF`),
accessed through `RD8/RD16/WR8/WR16` helpers with the original's
addresses. This costs 128 KB of the Loopy's 512 KB but buys:

- **Trace comparison by address.** A Mesen trace of the original and a
  host trace of the port log the same addresses, so `tools/tracecmp.py`
  reports the first frame and address that differ.
- **No re-derived structures.** An actor slot is `$2A` bytes at the same
  offsets because the code says so; nothing is reorganised on the way over.
- **Save/replay data** stays in the original's layout.

Hot structures may later get typed C accessors over the same bytes; the
bytes stay authoritative.

**Hardware the game touches** goes through `src/um_hw.h`:

| Original | Port |
|----------|------|
| `$4202-$4206`, `$4214-$4217` multiply/divide | `src/um_math.h` (immediate results; every call site waits before reading, as checked per site) |
| `$211B/$211C` → `$2134-$2136` (Mode 7 as a multiplier) | `um_m7mul` |
| `$2140-$2143` sound ports, `9D:8004` commands | platform sound backend (`platform/lp_sound*`), fed the same command/parameter pairs |
| PPU register writes, VRAM/CGRAM/OAM uploads (NMI `80:81AC`) | a render layer that reads the same shadow buffers the NMI uploads (`$1BE0` OAM, `$5200` CGRAM, the `$0280` VRAM queue) and maps them onto the Loopy VDP |
| Pad (`$4218-$421B`) | `platform/lp_input` mapped to the SNES bit layout |
| Save RAM `$70:0000` | Loopy SRAM, same layout |

**The kernel** (four cooperative tasks, `80:80E8`) is reproduced as the
same task order per frame. Tasks are ported as explicit state machines, or
as separate C stacks if a task's control flow is too deep to flatten;
decided per task and recorded here.

## How much code runs

Measured with `mesen/exec_census.lua` (Mesen, power-on to frame 3000, the
kernel's two wait loops `80:80ED-80F0` / `80:80F4-80F7` excluded):

| Scene | Instructions a frame |
|-------|----------------------|
| title (frames 400-1800) | 300 |
| attract demo 2 gameplay (871 frames) | average 7,982; minimum 655; maximum 15,762 (the demo's last frames) |

11,960 distinct instruction addresses ran. At that rate a mechanical
translation (a few SH-1 instructions per 65816 instruction, flags computed
only where a later instruction reads them) fits the frame; hot routines
can then be rewritten by hand, each rewrite checked against the
translated version's traces.

**Approach adopted:** routines are translated to C by a tool
(`tools/recomp65816.py`, from the disassembly listing and its M/X widths)
rather than typed in, so the arithmetic, carries and branch structure come
from the instructions themselves. Indirect jumps through data (actor
handlers, jump tables) use tables of the translated entry points found by
the listing and the census; an address the table lacks stops the core
with its value, which then becomes a listing entry. The kernel and the NMI
upload are written by hand against `docs/disasm.md`.

**What the translation does not cover runs in the interpreter**
(`src/snes/interp.c`), exactly but at about twenty times the cost: the run
loop steps any PC without a block one instruction at a time. The census
first ran to frame 3000, the title and the first demo, so every later
demo's own code was left out. The console log found it in the attract
run's field-3 demo, at 18.5 fields a game frame on the console (287 ms of
game code a frame). The census now runs from power-on to frame 23880,
where Mesen's test runner stops a script that heavy: 14,700 distinct
addresses, 94 entries in `tools/um_entries_exec.txt` (it writes its
ranges only at its last frame, so they were rebuilt from the per-address
`exec_mx.txt`, which reproduces the first census's 401 ranges exactly).
The translation went from 21,423 instructions to 23,201, and the field-3
demo to 1.9 fields a frame (12 ms of game code), with the 16000-frame
trace identical to the earlier port's. Real play reaches code no demo
does, so the census needs an input recording of play to cover it; until
then those paths run in the interpreter. The run loop caches a PC that
has no block, as it does one that has (`src/snes/run.c`): without that,
every interpreted instruction paid a binary search of the block table,
30% of the time in the field-3 demo.

The chunks that run from RAM are named by a 65816 address they hold
(`RAM_CHUNK_ADDRS` in `tools/recomp65816.py`), since new entries renumber
the chunks after them; the generator stops if one matches no chunk.

**Every indirect transfer, resolved from the ROM.** A census only covers
what some recorded run executed, and real play reaches actor and object
types no demo shows. So the code reached through the game's 41 indirect
jumps and calls is now found from the code and data that feed them, not
from runs:

- `tools/static_entries.py` (output `tools/um_entries_static.txt`) reads
  the two type tables: the handlers of all 64 actor definitions
  (`81:D3E9`, offsets `+0/+2/+4/+6/+$16/+$1A/+$1C`) and all 64 object
  structures (`82:A75B`, `+0` to `+8`), each record bounded by the next so
  the short records' neighbours' data is not read as handlers; and the
  targets of the cross-bank trampoline `80:8A04` (Y + 1 for each of its
  51 `LDY #imm; JSL $808A04` calls), which a trace only sees as the middle
  of a straight run.
- `tools/um_entries_ptrs.txt` lists the rest with the code that proves
  each: code pointers the game keeps in WRAM (`$94`/`$96` in object
  movement, `$90`/`$92`/`$96` in the replay menu and its scenes), the
  parameter blocks `81:B3F1-B420`, the slot templates `81:D96E-D997`, the
  return addresses pushed before indirect jumps, the decompressor
  callbacks, and exact lengths (`bound`) for three jump tables the tracer
  over-read (its walk stops at code only when that code is a target; the
  extra words had put entries at `80:8285` and `80:C8A5`, inside other
  instructions). A value stored to a pointer cell that decodes as data is
  a data pointer and is not entered (`82:883E`, `82:9274`).

`tools/um_widths.txt` now comes from the 23880-frame census, so the
trace decodes the line-segment wall walk (`80:CD45`, `80:CE36`) with the
8-bit A it runs with. Code the census never ran gets its widths from the
trace alone; where a `PLP` leaves them open and the two decodes of an
immediate overlap, only one stands, and it can be the wrong one. That
locked up the REPLAY menu's save (`82:C6BE`, docs/disasm.md "Replay
menu"); `tools/um_widths_static.txt` holds widths read from the code for
such places, after the census. Listing the immediates the trace decoded
both ways with no census width (the translator's `widths` against
`known_mx`) leaves only `80:CDC4`, in the tracer-only flow
docs/physics.md describes. The translation is 32,478 instructions in 7,342
blocks (from 21,423 and 4,741), run-time width tests 33 (from 108); the
cartridge ROM is 4,005,888 bytes (95.5% of the 4 MB window, so little room
is left for more code), RAM 97.8%. The host build
reports the instructions the interpreter ran (`umhost boot`, and
`UM_INTERP_PCS=1` lists them and who handed the run loop each one): none
in the 24,000-frame attract run or in any input schedule in `test/input`.

## Speed on the Loopy (measurements)

`platform/lp_main.c` shows the core's time per game frame as a bar.
LoopyMSE (which does not charge memory-access time, so hardware will be
slower):

| Build | Title frame, core |
|-------|-------------------|
| first translation: registers in `cpu`, `%` for ROM mirroring | ~24 ms |
| registers local to each chunk, bus fast paths | ~22 ms |
| + DMA fast paths for OAM/CGRAM/VRAM uploads | ~6 ms |
| + combined N/Z, addressing-mode fast paths, 150-instruction chunks | ~4 ms |

Attract-demo gameplay (field `$27`), core per frame: ~60 ms before the
last row's changes, ~34 ms after (LoopyMSE). A sampling profile
(`PROFILE=1`, `tools/prof_read.py`) spreads it over all game code rather
than one routine.

Direct page folded to 0 and no emulation-mode tests (`D_NONZERO`, `REP`):
at the same game frames (read from the frame counter in the screenshots)
the demo's core time went from 54 to 42 ms (frame ~2330) and from 34 to
24 ms (~2560); over the demo's play, 22-48 ms. The SH-1 code for a chunk
was still ~100 bytes per 65816 instruction: register copies spilled to the
stack in these large functions, and forward branches beyond `bt`/`bf`
reach becoming literal-pool jumps.

Only A, X, Y, S, DB, C and N/Z as chunk locals (the others in `cpu`):
chunk 010 11.4 KB (from 14.6 KB); demo core time at matching game frames
44 -> 34, 48 -> 38, 42 -> 34 ms; over the demo's play, 20-38 ms.

Measured with a screenshot every 10 frames and averaged over game frames
1800-2600 (single screenshots vary by several ms): 28.2 ms.

What did not help (kept as notes so they are not retried):
- Chunk size: SH-1 code is 75-76 bytes per 65816 instruction with 50,
  100 or 150 instructions a chunk (`--chunk-insts`).
- The fill-loop idiom at `80:905C` (`recomp65816.py` `idiom`): 8.8% of
  executed instructions in the demo (`mesen/exec_hist.lua`,
  `tools/exec_hist.py`), but 28.2 ms before and after. INX/DEY are a few
  SH instructions each, so counts of 65816 instructions do not say where
  the SH-1 time goes; that needs a profile of the SH-1 code itself.
- Copying the NMI's OAM and VRAM uploads with `memcpy` (`io.c` `DmaFast`):
  28.0 ms (from 28.2). The block profile (`PROFILE=1`,
  `platform/lp_profblock.c`, `tools/prof_blocks.py`) had charged ~5 ms a
  frame to those uploads. Its 2 ms tick seems to keep step with the frame
  (the NMI code runs just after each frame starts), so it over-samples
  code at fixed points in the frame. Use it to find candidates, and the
  averaged cost bar to judge them.

A static cost model (`tools/sh_cost.py`) charges each SH instruction in
the `-O2` chunk objects (`sh-elf-objdump -dl`) to the 65816 instruction
whose comment precedes its source line, then weights by the original's
execution counts. The ranking is skewed by cold paths that are compiled
but rarely run: `ADC #` (86 SH instructions, mostly the decimal-mode path)
and `LDA dp,X` (67, mostly the bus fallback) come out on top. The cost
that is paid on every execution is the chunk exit and entry at
`RTS`/`RTL`/`JSR`/`JSL` (~235 a frame in play). Each one saves the
registers, returns to the run loop, finds the chunk, reloads the
registers and goes through the chunk's switch, about 180 SH instructions
counted per `RTS`.

The title's own code is ~300 instructions a frame; what cost the time was
the NMI's 544-byte OAM upload (and the palette and VRAM uploads) going
through the I/O layer byte by byte.

## Translator rework for speed (2026-09-15)

The owner found the cartridge build unacceptably slow, so speed is the
priority and the code generator is being reworked. Size of the job: in
demo play the game runs ~8300 65816 instructions a frame, and the
generated SH-1 code is ~45 instructions for each. A core budget of ~8 ms
in LoopyMSE (the console is slower) needs ~12. Hand-written ideal C for
`81:E836-E86D` (flags only where read, the data bank and decimal mode
known, direct RAM access) compiles to 98 SH instructions for 25 65816
instructions. The current generator emits ~725 for them (static count,
cold paths included). So C output can get there: the translated code
stays C and runs on the host for exact checking.

Order, each step verified with the goldens and Mesen traces, then
measured with the averaged cost bar:
1. Flag liveness (`tools/flow65816.py`): N/Z, C and V are computed only
   where some path reads them before they are overwritten. Every flag is
   taken as read at exits the analysis cannot follow (JSR/JSL,
   RTS/RTL/RTI, indirect jumps, the frame hook, replaced routines,
   untranslated code) and by PHP.
2. Decimal mode: the decimal paths of ADC/SBC only where decimal mode can
   be set (reachable from the four SEDs), with a host trap elsewhere.
   **Done 2026-11-16** (`recomp65816.py` `decimal_windows`, xlat.h
   `XL_ADC8FB` and the rest, run.c `um_dflag_trap`). The four SEDs
   (`80:85AE`, `80:E82D`, `80:E8F7`, `80:E9DC`) each run straight to their
   CLD with branches only inside, no call, return or PHP; the `SEP #$B9`s
   the listing shows at `80:CCEB`, `CD55`, `CDDF` and `CE46` are
   overlapping decodes inside `CMP #`/`BEQ`/`LDA abs,Y` and never run. So
   every PHP pushes the flag clear, and the 16 PLP/RTI sites pull either
   their routine's PHP, the task switch's (`80:8174` from `80:817A`), the
   task stacks `80:8093` builds with P = 0, or the port's NMI entry (D
   clear, taken only at the frame hook). 22 instructions lie inside the
   windows and keep the run-time test; the other 2074 translated ADC/SBC
   are binary-only. The generator stops if a window ever leaves early or a
   SEP sets D. The host trap never fired in `scripts/verify.sh` (its six
   input goldens, idle to frame 21000 among them) or over movie 2823M's
   45,000 frames. ROM 3960 -> 3420 KB (96.7% -> 83.5% of 4 MB), the RAM
   chunks 16 KB smaller; console-priced play over the movie 1.909 -> 1.884
   fields a game frame (-1.3%), game time 15.50 -> 14.86 ms a frame.
3. Data bank: absolute addresses resolved without the per-access bank
   test where the bank is known, with a host trap.
   A census was tried for this and dropped. `mesen/exec_db.lua` records,
   per executed instruction of the original, which data banks it ran with,
   and `tools/db_from_exec.py` keeps those seen with exactly one
   (`tools/um_db.txt`: 11,165 of 11,960). Emitting the direct form for
   those trapped on the host at frame 2609 of the boot trace, inside
   `sub_008907`. That routine is called from `80:8578`, `80:88A9`,
   `80:88DD` and `80:EC16`, and also from `82:DC97`, so it runs with
   whatever bank its caller had. `80:8907` itself was seen with both banks
   and was excluded, but `80:8915` onwards was seen only with $82: in
   those 3000 frames the `BCC` at `80:8913` happened to branch away on
   every $80 call. The census was right about what it saw; its coverage
   was short, and a longer run took the other path. Cartridge builds
   compile the trap out, so an uncovered path would silently read the
   wrong 32 KB of ROM — that is a guess about behaviour rather than a
   measurement of it (`docs/methodology.md`), and no amount of extra
   census frames turns it into a proof. The census stays as a cross-check
   for a sound version: DB is provable where `PHK; PLB` sets it (260 of
   the 479 `PLB`s), propagated forward until the next `PLB`/`MVN`/`MVP` or
   a join that disagrees, the way `tools/flow65816.py` propagates flag
   liveness. What that could ever win, from the execution census
   (`tools/exec_hist.py`, emulated frames 2100-2900): 748,236 of the
   6,641,490 instructions executed address through DB (`abs` 554,147,
   `abx` 133,962, `aby` 60,127; `abl`/`ablx` carry their own bank), which
   is 935 a field and about 1,200 a game frame at the current rate. At the
   three to five SH-1 cycles a test costs, removing every one of them
   would save 0.23-0.38 ms of the 10.15 ms a game frame, and a sound
   analysis only reaches the provable subset of them. So it is parked
   behind chunk transfers, which cost about 3.3 ms. **Done the sound way
   2026-11-17** ("What runs from RAM" below, `db_analysis`).
4. Registers and transitions: full-width locals, cheaper chunk exits and
   entries, and calls instead of returns to the run loop where the stack
   use allows.

Measuring: a LoopyMSE dev build (`G:\LoopyUmihara\loopymse-prof`,
`--pc-profile FILE --pc-profile-from N --pc-profile-to M
--pc-profile-watch <um_frame address>`) charges every emulated CPU cycle
to the SH-1 address executing and records the game frame counter at both
ends. `tools/pc_profile.py` charges the cycles to functions, source lines
and 65816 instructions. LoopyMSE charges 3 cycles for an instruction
fetched from cartridge ROM and 1 from RAM, and nothing for data access;
one cycle is 62.5 ns. "Busy" below is cycles in cartridge ROM and RAM
code; the rest is the BIOS, mostly waiting for vsync.

| Build (demo play, emulated frames 3000-4500) | busy per game frame | fields per game frame |
|---|---|---|
| flag liveness (`1883d94`) | 33.1 ms | 2.56 |
| + OAM copy covers 544 bytes, direct block dispatch (`0e2bee5`) | 24.8 ms | 2.13 |
| + writes to known PPU/DMA registers without the bus decode, no variable shifts in VRAM marks (`4f91f52`) | 17.1 ms | 1.65 |
| + small hot callees inlined with checked returns, 45 call sites (`ed21bb2`) | 14.6 ms | 1.49 |

| + no variable shifts in the renderer's and sequencer's hot loops (`9a6ce59`) | 12.8 ms | 1.41 |
| + wider inlining: 132 sites, 5647 instructions copied (`4aecebd`) | 12.65 ms | 1.40 |
| + VRAM data writes skip the register switch (`d3899a7`) | 11.8 ms | 1.37 |
| + renderer: longword compares, unpacked rows, hoisted layer fields (`be2c387`) | 10.15 ms | 1.29 |
| + 500 instructions a chunk instead of 150 (`289169e`, `7eaccd6`) | 8.96 ms | 1.23 |

**Those figures are not comparable between builds.** Each was measured over
the same window of TV fields, but a faster build reaches further into the
demo within that window, so every build's window covers a different mix of
play, loading and cheap stretches. The error flatters the faster build, so
the ordering above survives; the magnitudes do not.

Compare builds content-matched instead: boot the same demo, run the same
5900 TV fields, and count the game frames each gets through. More is
faster, and it is the speed the player sees. The same binary measured twice
gives exactly the same count, so a few frames' difference is real.

| build | game frames in 5900 fields | fields a game frame |
|---|---|---|
| 150 instructions a chunk | 4390 | 1.344 |
| 400 | 4435 | 1.330 |
| 500 (`7eaccd6`) | 4447 | 1.327 |
| 600 | 4425 | 1.333 |
| 500 + chunk 24 in RAM | 4536 | 1.301 |
| 500 + chunk 28 in RAM | 4541 | 1.299 |
| 500 + chunks 24 and 19 in RAM | 4559 | 1.294 |
| + VRAM page marked once, `$2115` decoded on write | **4597** | **1.283** |

That last one is aimed at field loads, where `VramWrite` cost 6.76 ms a game
frame and the stretch runs at 2.38 fields a game frame against about 1.28
in play. Over the whole run it takes `VramWrite` from 36,567,348 cycles to
19,697,505 (-46%) and `io.c` as a whole from 98,337,637 to 81,048,022
(-17.6%). Busy time overall falls much less than that: the faster build
fits 38 more game frames into the same 5900 fields, so it does more game
work as well. The per-stretch figure is not worth re-measuring — a faster
build reaches each phase of the demo earlier, so the load lands in
different fields and the windows no longer line up.

So the whole chunk-size sweep is worth 1.3%, not the 12% the first table
implies, and running two chunks from RAM is worth 2.5% — the largest single
step since the renderer work. Steady play costing 15.6-16.2 ms a game frame
stands: that was measured inside one build, where the window problem does
not arise.

Raising the inlining limits (hottest blocks 400 -> 1200, callee 160 -> 220
instructions, 300 -> 700 copied a chunk) went from 45 to 132 sites for
0.19 ms: the first 45 had the value. ROM went from 69.7% to 74.4%.

Chunk size, swept at the same measurement (busy per game frame): 150 gives
10.15 ms, 250 9.21, 300 9.31, 400 9.16, 500 8.96, 600 9.41. The curve is
not smooth, because the boundaries fall on different blocks at each size,
so part of the spread is code layout rather than transfer count; 500 is
the best point measured and also the smaller ROM (74.90% against 75.68%
at 400). 141 chunks become 44. The gain lands where it was aimed:
translated chunk code 5.49 -> 4.73 ms a game frame, `run.c` 0.94 -> 0.75,
`um_run_frames` 0.75 -> 0.59. No compiler fallbacks at any size tried.

What the transfers cost at 500, from `tools/pc_profile.py`'s instruction
kinds: chunk entry and the block switch 0.71 ms a game frame, `RTS` 0.40,
`RTL` 0.23, `JSL` 0.13, `JSR` 0.12. A local `dispatch:` label in each
chunk, answering a return whose target is one of the chunk's own blocks
with a `goto` instead of `XL_SAVE` plus a return, a run-loop lookup and
`XL_LOAD`, was costed before being written and dropped: weighing every
call site by its execution count (`tools/exec_hist.py` counts against the
generated block table), non-inlined calls run only 34 times a field and
just 15 of those have caller and callee in one chunk, so the label would
be worth about 0.1 ms. The 132 inlined sites already carry the bulk of
calls (79 a field) and return by `goto` today. Chunk entries are therefore
driven by cross-chunk *branches*, which `jump()` emits as `XL_SAVE();
return UM_DIRECT(...)`, not by returns — which is also why enlarging
chunks paid: it turns those branches into plain `goto`s.

(Corrected 2026-11-16, "Transfers between chunks" below: the inlined
sites did not return by `goto`. Their test compared PB with the folded
bank, and the game runs in banks `$80-$82`, so every copy's return went
through the run loop; and over the whole game, real play makes 69 returns
a game frame into the chunk that had just returned, not demo 0's 15 a
field. The local return switch is now in.)

**The measurement window above is blended, and understates play.** Frames
3000-4500 mix real gameplay with a cheap stretch, and the cheap frames
dominate the frame count. Six 150-field windows of the same run:

| fields | game frames | busy/frame | fields/frame |
|---|---|---|---|
| 3000-3150 | 77 | 24.39 ms | 1.95 |
| 3150-3300 | 75 | 26.06 ms | 2.00 |
| 3300-3450 | 123 | 16.17 ms | 1.22 |
| 3450-3600 | 130 | 15.64 ms | 1.15 |
| 3600-3750 | 63 | 25.22 ms | 2.38 |
| 3750-3900 | 150 | 1.96 ms | 1.00 |

So 8.96 ms is not the cost of playing: steady play costs 15.6-16.2 ms a
game frame (1.15-1.22 fields), and is CPU-bound there, with only 3.6-4.1
ms outside the cartridge. Every step above was measured the same way, so
the ordering of the gains holds, but their absolute figures do not.
**Measure play with `--pc-profile-from 3300 --pc-profile-to 3600`.**

The commands, since two details are easy to get wrong: the symbol carries a
leading underscore, and `tools/pc_profile.py` shells out to `wsl` itself, so
it runs from Windows.

```sh
# The game-frame counter the profiler watches.
sh-elf-nm LoopyUmihara.elf | grep ' _um_frame$' | cut -d' ' -f1

# Comparing two builds: same demo, same 5900 TV fields, count game frames.
# Take the shared lock first (G:\Locks\loopymse-lock.ps1 acquire -Owner
# LoopyUmihara), or use scripts/emu.ps1, which takes it for you.
LoopyMSE.exe ROM.bin --pc-profile OUT.txt \
    --pc-profile-from 100 --pc-profile-to 6000 --pc-profile-watch <addr> \
    --exit-after-frames 6010 --no-sram-write --headless-fast
# OUT.txt line 2 reads "watch <addr> start G0 end G1 fields 5900": the score
# is G1 - G0 game frames, and more is faster. Busy ms a game frame is
# (total - other) / (G1 - G0) * 62.5e-6, from line 1.

# Where the time goes inside one build (play only; not a cross-build
# comparison), with --pc-profile-from 3300 --pc-profile-to 3600:
python3 tools/pc_profile.py OUT.txt LoopyUmihara.elf \
    --frames <G1-G0> --cycle-ns 62.5 [--by-line io.c]
```

`scripts/verify.sh` runs the exactness ladder (regenerate, both host builds,
both picture comparisons, the boot trace against Mesen, `check.sh`).

### In console cycles

Everything above is LoopyMSE's pricing: an instruction costs its fetch and
nothing else. The console also charges every data access, every
literal-pool load (a 32-bit one from the cartridge is two 3-cycle reads),
work RAM's rows (1 KB; a read 1 cycle in the open row and 3 in another, a
write 2 and 3) and every DMA. `--console-cost` in the profiling LoopyMSE
charges all of it (`src/core/sh2/sh2_cost.h` there): LoopyAttorney's
`BENCH=mem` ROM, the one photographed on a console, reads within 2.2% of
the photograph on every CPU line and within 4% on the DMA rates. The same
`--pc-profile` commands work with it, and the profile gains a `# split`
table of what the cycles went on, which `tools/pc_profile.py` prints.

`CONLOG=1` builds the console's side of the same measurement
(`platform/lp_conlog.c`): the normal game, which from power-on writes a
record every 64 game frames to save RAM (fields taken; game, picture and
VDP-upload time on the fine ITU1 clock). `tools/conlog.py` reads a dump,
and `--vs` compares two record by record: the attract run is the same
frames every time, so the records are content-matched by construction.

First figures, LoopyMSE pricing against console pricing (2026-11-15, the
`CONLOG=1` build of `19445df`'s tree), fields a game frame:

| stretch of demo 0 | LoopyMSE | console pricing | work a frame, console |
|---|---|---|---|
| steady play (game frames 2369-2560) | 1.08 | 2.08 | 24.2 ms (game 19.0, picture 3.5) |
| heavy stretch (1985-2368) | 2.0 | 2.9 | 41 ms |
| the first 4480 frames from power-on | 1.31 | 1.60 | |

A console ran the same `CONLOG=1` ROM (Floopy Drive, 2026-11-15): 7117
fields for the first 4480 frames against the model's 7157, every record of
the 169 within 3%, steady play 2.078 fields a frame as predicted. So the
console-priced emulator can stand in for the console when comparing
builds. The console's field is 16.741 ms by its own clock (59.73 Hz),
LoopyMSE's 16.655 ms.

The game costs about 1.5 times what LoopyMSE charged and the picture
conversion 2.3 times.

**The cartridge at one wait state.** The BIOS leaves WCR3 at `0xA800`,
two long waits on the cartridge (three cycles an access);
`platform/lp_wcr3.c` sets `0xA000` at boot, one long wait (two cycles).
On two Floopy Drives from different batches the `WCR3TEST=1` ROM found no
misread in eight data and four code passes over the whole image, and ran
six minutes of the attract run without a fault. One pass of the data and
code checksums took 0.869 and 0.660 of their time at the BIOS's setting,
the model's 0.866 and 0.660, and the first 4480 frames took 6305 fields
against 7117 (the model: about 6310). `CARTWAIT=2` keeps the BIOS's
setting. The profiling LoopyMSE keeps the bus controller's registers and
prices the cartridge by WCR3, so `--console-cost` follows the ROM's own
setting (`--cost-cart-rom N` overrides it, for a what-if). The largest console cost in steady play is still
instruction fetches from the cartridge (36% of all cycles, half the busy
time); data access to work RAM is about 12%, literal-pool loads 6%.

The heavy windows are field loads rather than play: `VramWrite` costs 6.76
ms a game frame there and `io.c` 11.40, against 4.06 ms for all translated
code, and every VRAM write in the whole 1500-field window falls inside
3600-3750.

Steady play, per game frame: translated chunks 10.5 ms (65% of busy),
`run.c` 1.6, `lp_snesvid.c` 1.3, `io.c` 0.9; within the translated code,
chunk entry 1.65 ms, `RTS` 0.98, the run loop 1.55. The entry cost is real
rather than an artefact of charging pre-comment lines to entry:
`_um_chunk_028` opens with seven register pushes and `pr`, a 60-byte
frame, then `XL_LOAD`, and because a 500-instruction function is short of
registers the compiler spills the values it has just loaded straight back
to the stack, before rebuilding `NZ` from `cpu.n`/`cpu.z` and checking the
switch bound — about 67 instructions, each run once per entry, 0.39 ms a
game frame in that one chunk. Loading only the registers an entry point
actually reads would save the loads and their spills together.

Loading only the registers an entry point reads was costed and dropped.
`XL_LOAD` materialises seven values on every entry and the compiler spills
them straight back, but every `JSR`, `JSL`, `RTS` and `RTL` is a chunk exit
that saves all of them, so those count as reading everything and liveness
propagates back from them. Measured over the generated block table with a
deliberately optimistic reading (loads and transfers taken as 16-bit, so
they do not read their destination) and weighted by the execution census,
registers still live at a block entry average **4.84 of 7**: `S` at 100%
of entries, `DB` 97.8%, `Y` 88.7%, `X` 86.2%, `A` 55.6%, `C` 42.4%, `NZ`
13.0%. That is an upper bound of 0.51 ms a game frame, about 3%, in return
for a validity mask at every `XL_SAVE` site and a forward must-valid
analysis to compute it — a poor trade with a real risk of silently
corrupting a register. One residual is worth keeping in mind: `NZ` alone
is dead at 87% of entries and is the dearest to rebuild (the `tst`,
`movt`, `rotcr`, `or` sequence in the disassembly), worth about 0.34 ms
for one value and one mask bit.

Grouping blocks by control flow instead of by address was tried and is
slower. Blocks were walked depth-first from each block's successors
(fallthrough first, then the branch target, then the call target, never
following an edge out of the bank), so that a routine and the routines it
calls would land in one function and transfer by `goto`. It verified
exactly — 3300/3300 and 3000/3000 picture frames, the boot trace, all six
goldens — and measured 17.76 ms a game frame against 15.9, 1.42 fields
against 1.19. The static counts say why it cannot work: address order
gives 7518 same-chunk `goto`s and 725 chunk exits, control-flow order
7614 and **838**, so it *raised* the number of transfers. The ROM's own
layout already keeps a routine's blocks together, and address order also
keeps each fallthrough adjacent; walking the call graph interleaves
routines and breaks that adjacency, which is the opposite of the intent.
What this does *not* settle is the `HOT_INSTS = 0` note about running hot
code from RAM. That failed because it placed hot *blocks* by address,
separating them from the cold code they branch to and turning those
branches into chunk transfers. Whole chunks do not have that problem and
do pay: see `RAM_CHUNKS` and the content-matched table above.

A `PROFILE=1` cartridge build (game frames 2050-2280, timed by its own ITU
clock) reports core 24.98 ms mean and 32 ms worst, video 2.83/10, present
7.95/18, with 914 of 4113 samples inside present. Those absolutes include
the instrumentation that build adds (a `UM_PROF_BLOCK` marker in every
block, a 2 ms sampler), so they overstate; what they show is the shape,
that the frame is core-bound and present is mostly the residual wait for
the next field.

The PC cache in front of the block table misses 1-2.5 times a frame on the
host (`umhost bench`, host-only counter), so `FindBlock`'s share of the
profile (~0.2 ms a game frame) is not worth a bigger cache.

In the first profile, moving between chunks cost ~4 ms of a field
(`FindChunk`'s page walk 1.2 ms, the run loop, compare-tree switches), and
the OAM byte loop 1.1 ms. By block, 75 KB of the hottest translated code
(static size) covers 71% of chunk cycles.

Hot blocks in RAM chunks (`HOT_INSTS`, `tools/um_hot_blocks.txt`), 900
65816 instructions placed by address: slower, 27.4 ms busy per game frame
(2.26 fields) against 24.8. Cut away from the cold code they branch to and
fall into, the hot blocks turned their gotos into chunk transfers: the run
loop went from ~1.8 to 3.4 ms per game frame and chunk entry from ~2.6 to
4.5 ms. RAM was 97% full. The option is kept at 0; hot code needs its
neighbours in the control-flow graph with it before this pays.

### The whole game (2026-11-16)

Everything above was measured on attract demo 0. `AUTOPILOT=1
AUTOPILOT_INPUT=<schedule> CONLOG=1` builds a cartridge that plays an input
schedule by itself (`tools/gen_autopilot.py` compiles it into
`src/um_gen/autopilot.h`; `platform/lp_main.c` latches the word for game
frame f + 1 before each frame, as `umhost boot` does; CONLOG records 255
frames each). With the schedule of TASVideos movie 2823M ("A published movie
as a reference" below), loopymse-prof `--console-cost` ran 100000 fields to
game frame 41715: 26 fields, both long ones, and most of the credits.
`tools/conlog.py` and a per-field summary of its records:

- Play takes 2.24 fields a game frame (by field 1.8-3.1; core 15-31 ms,
  picture 4-13 ms a frame): real play scrolls and moves far more than demo
  0's steady stretch (~1.3).
- Each field load is one game frame of 2.0-2.4 s, about as long as the
  original's (its video shows 140-220 black frames a load).

`tools/pc_profile.py --routines LISTING` over the whole run, as a share of
all cycles (19% are the BIOS, mostly the wait for the vertical blank):
translated chunks 38%; between routines (chunk entry and its switch 5.9%,
`RTS` 2.6%, `RTL` 1.5%, `JSR` 1.1%, `JSL` 0.9%, the run loop 4.0%) about
16%; the picture conversion (`lp_snesvid.c`) 20% (`Lines` 5.3%, `ObjFrame`
3.0%, `Span` 2.1%, `BmpFrame` 1.6%, `HdmaApply` 1.5%, `BmpDirty` 1.4%); the
I/O and bus model (`io.c`, `bus.h`, `um_rd8`) about 9%; libgcc's
variable shifts (`__lshrsi3`, `__ashlsi3`) 2.4%; sound 3.5%. By 65816
routine: the sprite builder `81:E811` 4.5% (with `81:E72A`, `81:E770`,
`81:E791` 6.1%), the collision `81:8B82` 2.7%, the decompressor 2.2%, the
credits 1.8%, the actor loop `81:9AA0`/`81:9AC3` 1.4%; no other routine
above 0.6%.

### Transfers between chunks (2026-11-16)

A chunk exit and entry is the dearest thing the translated code does: on
exit `XL_SAVE` and the epilogue, then the run loop's lookup, then the
prologue (8 register pushes), `XL_LOAD` with its spills and the N/Z
rebuild, and the block switch, about 70 SH-1 instructions before the
block's first. `umhost boot` now prints the run loop's chunk calls a game
frame by kind (direct block or PC, into the chunk that returned or
another, and of the PCs those right after a `JSR`/`JSL`), and
`UM_RET_SITES=FILE` / `UM_STEP_SITES=FILE` list them by address. Over the
movie's 45000 frames the run loop made 205 chunk calls a game frame, and
69 of them were returns into the chunk that had just returned.

Four changes, each exact over the movie (the port's trace byte for byte
the same as before), on `scripts/verify.sh` and on the 24000-frame
attract loop:

1. The inline copies' return test folds PB (`(PB & 0x7F) == bank`): it
   compared PB with the folded bank, so in banks `$80-$82` no copy had
   ever returned by `goto` (`80:81E7`'s copy sent its 44761 returns
   through the run loop). 205 -> 172 chunk calls.
2. A return switch in each chunk (`return_switch` in the generator): every
   `RTS`/`RTL` jumps to `xl_rts`/`xl_rtl`, a `switch` on the pulled address
   over the chunk's own return sites (blocks right after a `JSR`, or a
   `JSL` for `RTL`, 1133 cases in all); any other address leaves as
   before. The SH compiler crashes noted in `339c938` came from one switch
   over every block of a chunk; this one takes return sites only and
   compiles. 172 -> 137.
3. Nested calls (`call` in the generator, `um_ncall`/`um_nest` in
   `src/snes/run.c`): a `JSR`/`JSL` into another chunk, and `JSR (a,x)`,
   calls `um_ncall`, which runs the callee's chunk and, unless it comes
   straight back with the call's return address, dispatches as the run
   loop does until it does. Then the caller reloads its registers and
   goes on by `goto`. Whether a call nests only changes which loop
   dispatches what, since every loop takes a PC to its block the same
   way. Two rules keep each C level a live 65816 call frame
   (`src/snes/xlat.h`): a return switch takes its `goto` only if the pull
   left S at or below the innermost pending call's S (else that call's
   level takes it), and a call does not nest over a gone frame. Without
   them, a loop of `JSR ($B082,X)` at `80:B052` whose callee shares the
   return's chunk nested 40 deep. Now the deepest is 6; the frame hook's
   last-frame PC carries `UM_EXIT_FRAME` so no level takes it for a
   return; the cartridge nests while the stack pointer is above
   `um_nest_floor` (`tools/loopy.ld`, 3 KB over the stack's bottom).
   137 -> 57.
4. Chunks cut where the least control flow crosses (`cut_bank`): within
   380-620 instructions, at the block start with the fewest crossing
   edges, a loop's back edge counting 4, a call 0.25. Cutting at the first
   block past 500 had split hot loops (the credits' `82:D2A8-D2E4`, the
   collision code at `81:8C1F`). 57 -> 26.

With the transfers changed, the chunks run from RAM were chosen again,
from this build's whole-game profile (`tools/ram_chunks.py`, cycles a
byte against the RAM left): the chunk of the sprite builder, `81:E72A`
onwards, 17.5% of all chunk cycles in 60.7 KB. The two chunks chosen from
demo 0 no longer fit together with it. And the variable shifts that were
libgcc calls a time were rewritten as shifts by one: `DmaRun`'s channel
loop (8 a DMA start, the costliest), the Mode 7 product's byte, `Lines()`'s
HDMA channel loop and a `switch` GCC had made a bit test of.

Console-priced, the movie's schedule, the 136 records without a field
load (34680 game frames to game frame 41565), `tools/conlog.py A --vs B`:

| build | chunk calls a frame (host) | fields a game frame | core ms a frame |
|---|---|---|---|
| before (`7da9d88`) | 205 | 2.242 | 19.39 |
| inline copies return by `goto`, return switch | 137 | 2.141 | 17.64 |
| + nested calls (old cuts, old RAM chunks) | 57 | 2.124 | 17.33 |
| + flow-aware cuts, no chunk in RAM | 26 | 2.103 | 16.51 |
| + chunk `81:E72A` in RAM, no variable shifts | 26 | **2.061** | **15.65** |
| the same without nested calls | 98 | 2.083 | 16.19 |

The game core is 19% faster; the picture conversion, 9.5 ms a frame, is
unchanged and now 38% of the work. Nested calls are worth 1% of fields
(3.3% of the core) for 112 KB of ROM (96.9% of 4 MB used with them, 94.1%
without); each still pays a chunk entry, which is why they gain far less
than the trips they save. RAM is 96.3% used.

Then the picture conversion's costliest function, `Lines()` (5.3% of all
cycles): in real play the HDMA tables change every frame, so it rebuilt
its per-line arrays every frame, three scroll pairs for 224 lines, though
it reads BG1's only at line 0, and then composed BG2/BG3's `cur[]` from
them a line at a time with `1u << (y & 7)`, a libgcc call a line (GCC
kept the helper's address in a register, so the call sites did not show
in a search for its loads). Now BG1's scroll is kept for line 0 alone,
BG2/BG3's go straight into `cur[]` (H and V as its halves, set apart as
two arrays would be), the line bits come eight to a byte from a mask
shifted by one, and the main-screen OR/AND is taken a longword at a time.
The picture is the same as before over the whole movie (`umhost-vid
vidcmp` with its schedule: the same 43691 of 45000 frames exact and the
same decision counters; the other 1309 frames, in fields no earlier check
reached, differ from the reference renderer with or without this, 99.943%
of pixels equal over the run).

| build | fields a game frame | core ms | picture ms |
|---|---|---|---|
| the last row above (169 records, 36210 play frames) | 2.059 | 15.86 | 9.16 |
| + `Lines()` rewritten | 1.943 | 15.90 | 7.42 |
| + eight lines at once where all are shown or all hidden; `BmpFrame` tests a line as drawn first | 1.911 | 15.97 | 6.87 |
| + `80:8F34-9086` cut into a chunk of its own and run from RAM | **1.908** | 15.92 | 6.87 |

`CHUNK_CUTS` in the generator cuts a bank at given block starts before the
usual cutting: the OAM buffer routines `80:8F34`, `8F92`, `9009` and
`9048` held 3.4% of all cycles in 16 KB of a 41 KB chunk, too big for
the RAM left, so they became a chunk of their own (about 10 KB of SH-1
code) and run from RAM. Their cycles fell by a third, but play gained
only 0.2% (all fields 1.1%: they run in field loads too), and the cut
adds 3.5 chunk calls a game frame. The run loop's PC cache went from
1024 entries to 256 (12 KB to 3 KB of RAM): it now resolves about 30
PCs a game frame and misses 0.56 times a frame over the movie (0.15
before). RAM 96.0%, ROM 96.6%.

Tried and not kept, each against that build (1.908 fields a game frame,
core 15.93 ms):

- Every chunk compiled with `-Os` (`make CHUNK_CFLAGS=-Os`): the chunks
  are 2.2 times smaller (ROM 96.6% -> 60.6%, the RAM chunks 40 KB
  smaller) and the core 1% slower (16.09 ms, 1.919 fields). `-Os` only
  for the chunks outside the hottest 97% of cycles: ROM 82.7%, about 0.2%
  slower. Worth having when ROM runs short; nothing needs the room yet.
- `tools/um_hot_blocks.txt` (which the call inlining is planned from)
  taken from the whole game instead of demo 0: 137 sites, the core 3.6%
  slower (16.51 ms). Copying callees that themselves call into other
  chunks turns those calls into nested ones (57.2 a game frame against
  44.7). Copying only callees whose calls stay in the caller's chunk:
  96 sites, 26.4 chunk calls and 40.1 nested calls a frame against 29.5
  and 44.7, yet the core 1.6% slower (16.18 ms): the copies left out
  saved more than the nesting they cost. The host's transfer counts do
  not rank these; only the console-priced run does.
- Chunk cuts weighted by each edge's profiled cycles as well
  (`cut_bank`): more nested calls, not fewer.

### Routines written by hand (2026-11-16)

`src/snes/hand.c` holds C written for a 65816 routine, called at its entry
by the translated code (`HAND` in the generator: entry, function, last
address). It does what the routine's instructions do to the registers,
flags and memory, with the routine's own exits, and returns the PC it
leaves to, which the dispatch loops take like any chunk's result; it
returns 0, and the translation runs the routine instead, for a processor
state it was not written for (8-bit registers at entry, decimal or
emulation mode, a direct page other than 0). Host builds with
`UM_HAND_CHECK=1` run every call through the interpreter
(`src/snes/interp.c`) as well, from the same state, and compare the
registers, flags, PC and all of work RAM.

The first is the sprite builder, `81:E811-E9F6` (4% of all cycles in the
whole game, about 150 cycles a sprite piece): over the movie 197974
calls and over the attract loop 44783 more, none different from the
interpreter; the port's trace over the movie is byte for byte as before.
Run from RAM as a straight transliteration it saved only 18% of the
routine's cycles (core 15.93 -> 15.85 ms a game frame): the console
charges every work RAM access by its row, and with the code in RAM too
each data access to another row is dear. Kept in locals instead, the
direct-page and absolute words it works on (`$80-$8F`, `$027C`, `$027E`)
are read once and written back at the exit, which leaves memory as the
routine would (nothing else runs in between); writes leaving low RAM
write them back first and read them again after, in case a bank mirror
leads back to them. That took the routine to 2.9% of all cycles: core
15.66 ms, play 1.908 -> **1.897** fields a game frame. What remains is
mostly the piece records' reads.

The same lesson stands for translated code run from RAM: its gain is
smaller wherever it works on work RAM, since the code's fetches and the
data share rows.

The next candidate, the collision walk `81:8B82` with `81:906F`, is not
worth doing now (2026-11-17). Together they take 2.03% of all cycles over
the movie, and their direct-page instructions, the only part a version
with the words in locals saves on, 0.66%; the sprite builder's own
numbers put the gain over its RAM-resident translation at about 14%, so
about 0.3%. A hand version adds to the translation rather than replacing
it (the routine still runs translated when the C refuses a state), and
it needs work RAM to pay: at the sprite builder's 21.6 bytes an
instruction, about 14 KB, where 5 KB are free. Making room means taking
a chunk out of RAM, and the smallest, `80:DE3C`, is itself worth 0.3%.
(Room can be made another way: the BG1 char table `k8` in
`lp_snesvid.c`, 32 KB with an entry for every tile and palette, works as
a 2048-slot hash table in 8 KB, the movie still pixel-exact with the same
counters; but it costs the picture conversion 0.08 ms a frame, as much as
the sixth chunk the room would hold (`80:B25B`, -0.06 ms) gains. Not
kept, 2026-11-19.)

The second is the credits' frame, `82:D02B-D4A9` (2026-11-19). In the
ending the credits roll took two fields a game frame, half the SNES's
speed and so twice as long as their song: each frame was about 20 ms of
work, 3 ms over a field, and a third of it was this routine (108,000
cycles a frame translated), short loops over the 96 OBJ slots and the
characters on screen: clear the slots' used and loaded bits, step the
credits counter, for each line on screen walk its string (`82:D298`):
find or take a slot for each character, copy its glyph from the ROM into
`$7E:C000` when new, write its OAM entry; then queue each run of newly
loaded slots for VRAM (`82:D0BE`, through `80:8AA4`). The hand version
(`Credits` in `src/snes/hand.c`) stops wherever the original calls out of
the routine: the music fade `80:89E9` and the colour fade `82:CF98`
(only in the last 121 frames), and `80:8AA4` for each upload (116 over
the whole roll). The translated code runs those and comes back in at
`82:D07E` or `82:D0BE`, the two other `HAND` entries, so one credits frame
is normally a single call. It writes the stack bytes the original pushes
(they stay in work RAM below S), keeps the direct-page words in locals,
and refuses a stack that could overlap the words it works on. Over the
movie the interpreter check found all 7133 calls equal (205107 hand calls
in all), the trace against the original is unchanged and the movie stays
pixel-exact. Console-priced, the routine went from 108,000 to about
29,000 cycles a frame (from the cartridge; it needs no RAM), and the ending
(records 146-168 of the movie, 5865 game frames; 143-145 are still the
last field's play) from 1.978 to 1.037 fields a game frame, 11602 ->
6081 fields: the SNES's pace, so the roll keeps with its song again. The
whole movie took 75276 fields instead of 80604. With `PIPELINE=1` the
ending 1.245 -> 1.008 fields a game frame, the movie 60111 -> 58721.

The conlog's "play" figure is every record without a field load, which
includes the credits: it went 1.766 -> 1.619 with this alone, while
records 89-141 (play only) stayed at 1.71.

**The converter's short loops** (2026-11-19, `407f01a`, `8c4878d`). The
per-line loops of the picture conversion cost as much in their count and
branch, and in work RAM's change of row between the two arrays they
read, as in their work: two or more words a pass with each array's words
loaded together took `LP_SnesVideoFrame` (with `Lines` and `HdmaApply`
inlined) from 1408M to 1133M cycles over the movie and `BmpFrame` from
454M to 403M; video 6.87 -> 6.43 ms a game frame, play (records 89-141)
1.713 -> 1.681 fields a game frame, the movie 75276 -> 74103 fields.
Not kept: the OAM scan in `ObjFrame` with the hidden test as one compare
(the same code came out), and `BmpFrame`'s slow path reusing the pair it
had loaded (its own cycles 403M -> 449M, and its 56 bytes more moved
`ObjFrame` 35M cycles dearer by layout alone). That last figure is the
noise floor of this kind of change, about 0.2% of the movie. Measured
after it (`6bb1a53`): `BmpDirty` comparing map words as halfwords,
410M -> 368M cycles, the movie 74103 -> 73924 fields, play 1.674;
`Lines` reading the other slot's mask only for a mixed group, 5M;
`Row4` loading its four VRAM bytes before the table words, nothing (the
compiler's schedule was already that). Then (`6f41adc`): `ObjDirty`
looking up only the 18 cache origins whose sprites can reach a written
page instead of 32 per page, `ObjFrame` (with it inlined) 1470M -> 1379M
cycles; the OAM entry packed from its known ranges, 9M; `Span`'s map
word as one halfword and its pixel without a branch, 3M; the movie
73924 -> 73756 fields, play 1.665. And one not built: `BmpFrame` could
skip its line compare when every bitmap line is recorded off (a strip
frame), but counted on the host over 20000 frames of the movie that is
never so (0 of 21138 compares; the strip is used in 8% of them, play
draws its layers line by line). Three more, none kept: copying a
redrawn line from another line of the bitmap that shows the same plane
row and scroll (counted on the host: the per-line redraw runs in 105 of
20000 frames, 11674 lines, and none is already on screen; what `Span`
draws in play is mostly the cells the map changes, `BmpCells`); skipping
`BmpFrame`'s compare when neither the line slot nor the bitmap's lines
changed since a compare that found nothing (`BmpFrame` 403M -> 414M
cycles, 244 bytes more: it rarely holds); and the OAM scan taking a
second parked sprite at once (`ObjFrame` 1379M -> 1395M).

On the translated side, N and Z kept in `cpu` as the one word the chunks
hold them in (`cpu.nz`, read with `um_n()`/`um_z()`), so that a chunk's
entry, exit and every nested call move it as it is instead of building
it from two flag bytes and splitting it again: exact (the movie's 205107
hand calls and its trace as before), and over the movie the entries and
switches 586M -> 528M cycles, RTS, JSR and JSL 60M less. But the code
the compiler made around it moved four RAM chunks' hot spots, `81:E72A`'s
chunk alone +58M, and the movie took 73861 fields against 73756. Not
kept (2026-11-19); with a layout made insensitive to such shifts it
would pay about 0.7%. The game code
is flat (no routine above 0.6% that is not already by hand), and the
remaining large levers are the owner's: `PIPELINE=1` as the default (V8;
play 1.68 -> about 1.23), the sound tick rate, or drawing every other
frame.

### Publishing in the blank from the clock interrupt (PIPELINE=1)

A frame's work in play is about 23 ms, and the main loop then waits in
`bios_vsync()` for the next blank, so nearly every frame takes two whole
fields (33.5 ms) and the CPU idles for the rest. `PIPELINE=1` (the
default since 2026-11-22, decision V8, after the owner played pipeline10
and normal10 on the console and preferred it; `PIPELINE=0` turns it off,
and `BARS=1` implies that) stops waiting: the main loop stages the picture and marks it
queued (`LP_VideoQueue`), and goes straight on with the next game frame;
the 2 ms clock interrupt publishes the queued picture when it lands early
in a blank (`LP_VideoBlankTick`, reading `VCOUNT`, which is `$1D9-$1FF`
below the picture as LoopyAttorney's interrupt-time OAM pokes rely on),
unless the staged uploads are large. Before staging the next picture the
main loop makes sure the last one is out (`LP_VideoWaitQueued`,
publishing it itself at the next blank if the interrupt has not), so
nothing is staged over a picture still waiting and the game never runs
ahead of the screen. The game, its input (sampled by the same interrupt)
and the picture are unchanged; a frame now takes as long as its work
plus the wait for a blank, so frames show for one field or two, unevenly,
where now they show for two.

What it needs from the console, and only a console can say: `VCOUNT`
read from the interrupt, the publish (palette, OAM, registers, about
0.5 ms) from interrupt context inside the blank, and the BIOS doing
without `bios_vsync()` calls during play. The console log counts a
frame's fields from the blanks the interrupt sees (`LP_ConLogPipeFrame`).

Measured console-priced over the movie (2026-11-16, against `e6a211a`):
play 1.897 -> **1.539** fields a game frame (-18.9%), all fields -17.4%,
the same game frame and field number at every record; the game core
15.66 -> 15.93 ms (the publish now falls inside it), the picture
unchanged. Screenshots from the emulator at fields 6000 and 20000 show
the picture as without it. The attract run (no input, `CONLOG=1`):
1.323 -> 1.027 fields a game frame (-22.4%), the same field number at
every record, the demos and title shown as without it (a faster run
reaches each scene in other fields, so screenshots compare by scene, not
by field). It stays off until the owner chooses the uneven pacing and a
console confirms it. With the later work below (`9027f8e`): play over
the movie 1.773 -> **1.413** fields a game frame. (The attract figures
here, 1.027 and later 0.959, were flattered by a bug found 2026-11-17:
a frame quick to make, like the title's, could be published twice in one
blank, so the game ran ahead of the screen, 1.45 game frames a field on
the title. One publish a blank now; see below.)

The interrupt comes every 2 ms, about 31 lines, and published only when
it landed in the blank's first 22 lines, so about three blanks in ten
went by with a frame waiting; the main loop then stalled in
`LP_VideoWaitQueued` before staging the next. It now also takes a tick in
the picture's last 9 lines (`$D7-$DF`, after which the next tick would be
too late) and waits there for the blank, at most 0.57 ms; and it takes up
to 4 KB of staged tile and bitmap bytes (was 2 KB; about 0.75 ms by the
console's DMA, so the interrupt stays near 1.3 ms of its 2; larger frames
the main loop publishes in the blank as before). Over the movie, play
with `PIPELINE=1` 1.407 -> 1.303 for the wait, -> **1.284** for the 4 KB
(about 47 game frames a second); work is 20.1 ms a frame, so about 1.3 ms
a frame is still waiting, which only staging into a second set of
buffers would remove (no RAM for it now).

At most one frame is published a blank (`pipe_done_blank`, set by a
publish and cleared when the interrupt or the main loop sees a picture
line). Before, a frame quick to make (the title's, 1.4 ms) could be
published early in a blank and the next one in the same blank's early
lines: the attract log showed the title at 128 game frames in about 89
fields, faster than the SNES. With the fix the title runs one game frame
a field exactly, and the attract demos' play takes 1.082 fields a game
frame (1.321 without `PIPELINE`).

The staging is then committed rather than waited on: `LP_VideoQueue`
copies what the frame changed (palette, OAM, registers, up to 16 changed
map rows; a frame with more, a screen load, goes out from the live
shadows at the next blank as before) into a snapshot, and the upload
queues are two halves that swap there, so the next frame's conversion
starts at once and only the next commit waits for the last frame to be
out (`PublishSnap`; a live half that fills, or a burst written at once,
waits for the committed frame first, so VRAM is written in frame order).
3 KB of RAM (99.6% with `PIPELINE=1`). Play over the movie 1.285 ->
1.271 fields a game frame (-1.1%; the snapshot costs 0.13 ms of picture
time), the attract demos' play 1.078 -> 1.071, the title still one game
frame a field; the emulator's screenshots through the attract run show
no fault. Less than the 1.3 ms of waiting suggested: most of it is the
wait to commit, which only a faster frame removes.

Against `7da9d88`, over its 136 records, play takes 13.4% fewer fields:
2.242 -> 1.940 a game frame (core 19.39 -> 15.70 ms, picture 9.48 -> 7.65).

### What runs from RAM (2026-11-16)

The framebuffer (`lp_video.c`, 57 KB) is drawn only by `BARS=1` and
`WCR3TEST=1` builds; the SNES picture never uses it. Other builds now
neither clear nor blit it, and its routines run from RAM only where it
exists (`FB_RAMFUNC`): the linker keeps `.ramfunc` whole, so in RAM they
had kept both themselves and the array. RAM 94.6% -> 82.7%.

The functions outside the translated chunks were then ranked by profiled
cycles a byte (`tools/hot_functions.py`): sixteen small ones still in
cartridge ROM took about 17% of all cycles in 7.2 KB, against 108,000
cycles a byte for the best chunk. They now run from RAM (`UM_RAMFN` in
`src/snes/bus.h`, `LPS_RAMFN` in the sound library's port header,
`LP_RAMFUNC`): the chunk calls (`um_ncall`, `um_nest`, `um_run_frames`),
the I/O paths (`IoWrite`, `PpuWrite`, `um_io_rd`, `um_io_wr`,
`um_ppu_wr`, `um_vram_wr`), the APU (`um_apu_tick`, `GroupStep`,
`um_apu_status`), the sound ticks (`LP_SoundTick`, `LPS_Tick`,
`LPS_SeqTick`, `LPS_SfxTick`, `LPS_VoiceTick`, `LPS_MidiTxTick`), the
clock interrupt and `LP_ClockFine`, and `Publish`. Console-priced over the
movie: play 1.876 -> 1.860 fields a game frame (-0.8%), the core 14.88 ->
14.52 ms; RAM 84.2%.

Translated chunks gain less from RAM than their profile suggests: a build
with none in RAM (`UM_RAM_CHUNKS=` in the generator's environment) is
only 0.3% slower in play than one with the two chosen chunks (1.876 ->
1.881), and a chunk's cycles fall by 13-19% in RAM (`80:8F34`'s 1.01 ->
0.82 G, `81:E72A`'s 0.60 -> 0.52 G over the movie): its data are in work
RAM too, and every access to another row is dear. `tools/ram_chunks.py`
must rank from such an all-ROM profile, since a chunk already in RAM is
charged RAM's cheaper fetches. Ranked so, with the framebuffer's room,
`81:8B6C` (the collision routines, 42 KB) and `80:8000` (the kernel,
29 KB) joined `80:8F34` and `81:E72A`: play 1.860 -> 1.848 fields a game
frame (-0.6%), the core 14.52 -> 14.23 ms; RAM 98.1%, `PIPELINE=1` too.
(`82:CD66`, ranked between them, runs only in the credits.)

The console model charges work RAM by 1 KB row, one row open at a time:
a miss costs three cycles against one, and code run from work RAM loses
its row to every access its data make elsewhere. Over the movie about a
fifth of all cycles were such misses (fetch 7.8%, read 8.0%, write 5.4%).
The CPU's own 1 KB (`0x0F000000-0x0F0003EF`, the BIOS keeps the last 16
bytes; LoopyAttorney runs code there on the console) is one cycle an
access and no part of work RAM, so it now holds `.onchip`
(`tools/loopy.ld`, copied up at boot by `boot/crt0.c`): the 65816
registers `cpu`, which every chunk entry loads and every exit stores,
`um_nest_stop`, the ROM bank table `um_rombank` (now 64 entries, indexed
by `DB & $3F`: a bank and its mirror $80 above are the same LoROM bank),
and the six functions with the most cycles a byte (`LP_ClockISR`,
`LP_OamSet`, `LPS_Tick`, `LPS_VoiceTick`, `um_vram_wr`, `um_ncall`):
864 bytes (`UM_ONCHIP`, `UM_ONCHIP_FN`, `LP_ONCHIP`, `LPS_ONCHIP`).
Play 1.842 -> 1.813 fields a game frame (-1.6%), the core 14.16 ->
13.54 ms. Then the SNES work RAM image went onto a 1 KB boundary
(`.um_wram` in `tools/loopy.ld`; `.bss`'s `SUBALIGN` undid the array's
own alignment): it had started 0x9C bytes before a row's end, so the
direct page straddled two rows. With `um_apu_tick`, `um_apu_status`,
`um_ppu_wr` and `um_io_wr` on-chip as well (936 bytes in all): 1.813 ->
1.809, the core 13.47 ms.

When a tile a bitmap layer uses changes, `BmpDirty` looks for the map
cells that show it; it now scans only the map rows some line shows
(`RowMask`; `AddCell` dropped a cell in any other row anyway). The same
cells, the same decision counters over the movie; picture 6.97 -> 6.76
ms a game frame, play 1.809 -> 1.797.

Tried and not kept: the picture conversion (`lp_snesvid.c`, every
`LP_RAMFUNC`) run from the cartridge, on the thought that its data
accesses cost its work RAM fetches their row anyway, and a cartridge
fetch is two cycles at one wait state. The picture took 6.97 -> 8.61 ms
a game frame: its loops keep enough fetches on their row to stay in RAM.

The OAM-slot fill (`80:905C`, the one loop idiom) now stores each 16-bit
value with one halfword store where the first is aligned (xlat.h
`UM_LE16`): play 1.845 -> 1.842, the core 14.23 -> 14.16 ms.

The data bank is now proved where it can be (`recomp65816.py`
`db_analysis`; step 3 of the September plan, done the sound way). DB
changes only at PLB, MVN and MVP, and the port takes no interrupt but the
NMI at the frame hook, so: it is unknown wherever the run loop can enter
other than along a static edge (the CPU vectors, every entry-file entry
and table target, the jump tables the tracer enumerates itself, the
hooks, the replaced and hand-written routines; every indirect transfer is
resolved into those), and a routine's entry otherwise meets its direct
callers' banks; PLB takes a byte pushed in the same block by PHK, PHB,
PEA or `LDA #; PHA` (any other stack or memory change in between forgets
it); a block move sets the destination; joins meet. A call keeps it only
into a routine that provably returns to its caller with the caller's
bank: pushes and pulls of known widths balance exactly at every RTS/RTL
on every path, never below the entry; no S-relative store, TCS or TXS;
no block move, indirect transfer or RTI; a PLB only of a byte that PHB
pushed while the bank was still the caller's (so `PHB; PHK; PLB ... PLB;
RTL` qualifies); and all it calls is the same. The one assumption is that
the game rewrites a return address only through S-relative stores or
pushes (which are followed), never by an absolute store into a stack.
The stack discipline is what the first version lacked: `82:DC3A` sets
the bank with `PHK; PLB` and calls the trampoline `80:8A04`, which pushes
its target and returns to it, and the host check stopped the movie at
`82:DC5B` with bank $7E. Where the bank is proved, an absolute access
skips the run-time test (or goes straight to work RAM for $7E/$7F), and
host builds check every such access (xlat.h `UM_DBCHECK`, run.c
`um_db_trap`). Proved at 7390 of 32601 instructions, 236 routines keep
it; no check fired over the movie's 45000 frames or `scripts/verify.sh`.
(Later the targets of the jump tables the tracer reads itself take their
dispatching `JMP`/`JSR (abs,X)` sites' bank: 7423 instructions, 249
routines; the entry files' tables, whose dispatch the listing does not
show, stay unknown. `UM_MOVIE=` runs the movie in `scripts/verify.sh`.)
ROM 3416 -> 3312 KB, RAM 23 KB less (the RAM chunks). Play 1.797 ->
1.779 fields a game frame (-1.0%), the core 13.50 -> 13.20 ms. The RAM it
freed took a fifth chunk, `80:DE3C` (next in the all-ROM ranking but for
the credits' `82:CD66`): 1.779 -> 1.773, the core 13.06 ms; RAM 98.6%
with `PIPELINE=1` as well.

Code in work RAM pays for a hot loop that straddles a row boundary. The
hand-written sprite builder grew 13% dearer when unrelated code moved
(737 -> 832 M cycles over the movie); its hot loops lie about `$228-$4E7`
into the function, so it now has its own section placed `$200` into a
row (`.ramhand` in `tools/loopy.ld`), which keeps them in one: 810 ->
721 M cycles, play 1.771 -> 1.766, the core 12.85 ms; RAM 99.0%. (The
offsets move if `hand.c` changes; `tools/row_heat.py` shows where a
function's hot code lies by row.) The same for `ObjFrame` (hot loop about
`$7C-$47C` in) and `ObjCopy`, each placed to keep its hot code in one
row, did not pay: play 1.766 -> 1.770 (`ObjFrame` 3% dearer, `ObjCopy`
2% cheaper). Their cost is their data and their calls, not where their
own code lies; not kept.

Tried and not kept: `$0080-$00FF` (the direct page's scratch bytes, where
plain direct-page instructions spend 14.5% of the translated code's
cycles) mirrored on-chip, constant-address reads served from the mirror
and every write path keeping it equal (host builds compared the two every
frame, which caught the one slip at once). The extra store on every write
that may land there, every stack push included, grew the chunks 16% and
cost more than the reads saved: play 1.779 -> 1.826, the core +0.96 ms.

## Save RAM

The game's 2 KB battery RAM (`$70:0000-07FF`) is the Loopy cartridge's
save RAM at offset `0x1800` (`src/snes/bus.h` `um_sram`). The game reads
and writes it directly, so it validates, formats and fills it itself, as on
the SNES cartridge (`82:C1E5` check, `82:C310` format; `docs/disasm.md`).
The lower part of the 8 KB holds `PROFILE=1` builds' dumps
(`platform/lp_main.c` from 0, `platform/lp_profblock.c` from `0x1000`).
Host builds keep it in RAM, starting at zeros like Mesen with no `.srm`.

## Compiler constraints (sh-elf-gcc 13)

The translated chunks crashed the SH cross-compiler (segmentation fault
in cc1). Found by bisecting chunks block by block:
- jumping back to a chunk's own dispatch switch after RTS/RTL/indirect
  jumps → dynamic transfers return to the run loop instead;
- 16-bit AND/ORA/EOR results that are then tested, with the RTL combine
  pass on → a chunk whose compile fails is compiled again with
  `-fdisable-rtl-combine` (Makefile); 2 of 141 chunks need it.
Chunks are 150 instructions. `-Os` instead of `-O2` is slower (demo core
29.2 ms against 28.0 ms).

## Verification ladder

1. **Decoders** (`tools/um_*.py`) against WRAM/VRAM dumps from the original
   (hashes in `test/golden/`).
2. **Host core** (`umhost replay`) against Mesen traces of the ROM demos,
   frame by frame, by WRAM address.
3. **Cartridge core**: the same replay on the Loopy (LoopyMSE, then
   hardware) emits a per-frame hash chain equal to the host's.
4. **Picture**: frame-matched screenshots of Mesen and LoopyMSE compared
   pixel for pixel (after `DIFFERENCES.md` rendering changes are applied to
   the reference).

   **Reference renderer** (`src/snes/ppu_render.c`, `umhost shots`,
   `mesen/screen_trace2.lua`, `tools/screenbest.py`): the SNES picture
   drawn from the port's PPU state. Boot logo and title: equal pixel for
   pixel. Attract demo, 111 frames: 2380-3000 equal at the same frame;
   2090-2350 alternate between the same and the previous frame at 98-100%
   (the original repeats a picture when a frame's work overruns); the
   pre-play camera pan (`82:CAA4`) writes registers mid-frame and matches
   72-85% at any frame offset.

   **Loopy renderer** (`platform/lp_snesvid.c`, mapping in
   `docs/video-design.md` section 9): the SNES picture as Loopy layers,
   checked against the reference renderer, with decision V1 applied to the
   reference (no water darkening).
   - Host: `umhost vidcmp ROM LAST` draws the staged layers through a Loopy
     VDP model (`host/lp_video_host.c`, after LoopyMSE `render.cpp`) and
     compares every frame. 16000/16000 frames match exactly (boot logo,
     title, attract demos, 12 screen loads). With `UM_INPUT` (the schedules
     verified above): `field0_play` 1800/1800 and `field0_demo0` 3000/3000
     frames exact, covering the field start banner and real play.
     `field0_idle` to 212000 frames: exact on every frame through the last
     time-up, the player collapsing, game over, the pattern screen, the
     title and an attract demo in another field. Game over by time-up shows
     no spotlight (checked every 20 frames from 206000 to 206600), so V4
     is not exercised by it. (Corrected 2026-11-22: neither renderer did
     colour math then, so no host picture could show the spotlight; the
     time-up game over is the same `82:DC3A` screen. Both draw it now,
     decision V4 in docs/video-design.md section 11. The cartridge's
     spotlight code is kept out of line (`noinline`): GCC had inlined it
     into its work-RAM callers, and the extra 800 bytes there pushed the
     1 KB-aligned hand-written sprite routine and then the SNES work RAM
     image past the end of RAM.) `title_replay` and `title_stereo`: 2000/2000
     frames exact each (the REPLAY list window, the MONAURAL switch).
   - LoopyMSE: `tools/loopycmp.py` matches 350 screenshots (one every 20
     emulated frames up to 7000) with reference renders of the same game
     frames: all 350 match exactly.
   - Cost in demo play (LoopyMSE, `PROFILE=1`): 5.1 ms a frame on average,
     22 ms at worst.
   - `BARS=1` builds show the core cost bars instead of the picture.

   **Input** (`UM_INPUT=file umhost boot`, `mesen/wram_trace.lua` with
   `INPUT=`): the same pad schedule given to both. Mesen's controller input
   does not reach the game in its test runner, so the original gets the pad
   at `80:8134`, after the kernel has built `$0240` from `$4218`; the port
   gets it through `$4218`. `test/input/field0_play.txt` (Start at the
   title, then walking, jumps, casts, panning and crouching in field 0):
   1800 frames, every WRAM, VRAM and pad hash equal (only `$0200`'s lag
   count and the frame-1 power-on CGRAM/OAM differ, as without input).
   `test/input/field0_demo0.txt` (Start, then attract demo 0's pad words
   from `tools/um_demo.py` played in a real game of field 0 from frame
   640; by frame 2400 the player is back at the field's start): 3000
   frames, the same result.
   `test/input/field0_pause.txt` (Start pauses play at 1000, the "PAUSE!"
   screen shows, Start resumes at 1120): 2400 frames, the same result.
   `test/input/field0_idle.txt` (Start at the title, then nothing): 21000
   frames, the same result. In that time the life counter drops and the
   field restarts; the timer does not run out, so game over is not reached.
   The same schedule continued to 212000 frames (the original in 11 joined
   segments) loses every life to the timer: game over just after frame
   206000, then the title and an attract demo. 212000 frames compared:
   every WRAM, VRAM and pad hash equal except the low-RAM hash at frame
   75445, a lag frame on the original (`$0200` advances by 2), equal again
   from the next frame. Not a `check.sh` golden (too long for the
   sanitiser build).
   `test/input/title_replay.txt` (Down, Start: the REPLAY list window) and
   `test/input/title_stereo.txt` (Down, Down, Start: STEREO switches to
   MONAURAL): 2000 frames each, the same result.
   The host trace hashes of all of these are `scripts/check.sh` goldens,
   and `umhost vidcmp` with the same schedules is exact on every frame
   (pause 2400/2400, idle 21000/21000).

   **Attract loop, 16000 frames** (no input; all three demos, fields 0, 3
   and `$27`): 15998 frames equal. At frames 4401 and 12683 the original's
   frame work overran into an extra NMI (`$0200` advances by 2). That NMI
   had already emptied the upload queues when the trace sampled them:
   `$0220` (end of the line-dot upload), `$0280`, flags `$0229`/`$022B`, the pad copy
   `$024C` and `$02F2` (dump `DUMP_AT=4401` against `UM_DUMP_AT`). The
   low-RAM and OAM hashes differ on that one frame and are equal from the
   next. The port takes one NMI per frame, so this lag timing is not
   reproduced.

   Mesen's test runner stops a long script by itself (around 26000 frames
   of this trace), so long traces of the original are joined from
   segments: `tools/mesen_segments.py` ends each segment with a save state
   and loads it in the next. Two joined segments are equal to one run.
   The trace sets the pad cells at `80:8134` on every run (pad 2 = 0),
   because what Mesen returns in `$4016`/`$4017` bit 0 depends on devices
   on the PC.

   **A published movie as a reference** (2026-11-16). TASVideos movie
   2823M (the "sightseeing" run, BizHawk 1.9.1, bsnes "Compatibility",
   made on a ROM identical to ours) plays 26 fields, the two long ones
   `$08` and `$3E` among them, then the ending. The movie stays outside the
   repository (`../ref/tas/`), and so does everything derived from it.
   - Replayed frame by frame it desyncs in field 0: every frame that sends
     a sound effect waits for the SPC700's echo (`9D:817C`, 78-277 scanlines
     in Mesen), so Mesen and bsnes lag on different frames, and each
     mismatch moves every later input by a frame; field loads (sample
     uploads, fade waits) differ by several frames.
   - The game logic depends only on the pad word of each game frame, so
     the movie is replayed by game frame instead: BizHawk plays it with
     `bizhawk/movie_log.lua`, which logs its own lag flag and `$0240`
     on every frame, and `tools/tas_bizlog.py` turns the frames that are not
     lag into a schedule in the `test/input` format (the k-th pad read from
     entry k + 1). With `tools/mesen_segments.py` the original follows it
     exactly: all 26 field changes on BizHawk's game frame + 1, then the
     ending, the credits and the title by frame 45000.
   - The port on the same schedule (`UM_INPUT`) left the original at game
     frame 6837 in field `$08`: the line solver's `80:CDAC` runs with an
     8-bit A after `JSR 80:CE86` returns with one, so its bytes are
     `BIT #$FF; BNE; STY $80`, but the static trace had decoded them with
     the caller's 16-bit width (`BIT #$D0FF; ASL $8084`) and no census had
     run them. The census of the movie (`mesen/census_input.lua`,
     `tools/census_input.py`), merged with the attract census (its widths
     kept; 8056 new addresses), regenerated `tools/um_widths.txt` and
     `tools/um_entries_exec.txt`: 32601 instructions, none interpreted on
     the movie.
   - Now, 45000 game frames: high RAM, `$023E`, `$025B`, `$0204` and
     `$0240` equal on every frame. Low RAM differs on 125: 13 single lag
     frames as in the attract loop (dumps at 4949, 9046 and 28260 differ
     only in those cells), and 12206-12221 and 31726-31822, where only
     `$1A04/$1A06` differ: the port's sound model reports the end of an
     effect (`$2143` bit 0) at other times than the SPC700, so the other of
     two overlapping effect requests is taken (docs/audio.md "Effect
     request"); nothing but the effect request reads them.
   - Width check: `make -f Makefile.host XCFLAGS=-DUM_WIDTH_CHECK SAN=0
     BIN=./umhost-wcheck OBJDIR=obj-wcheck` reports every instruction that
     runs with an M or X width other than the one it was translated for
     (`src/snes/xlat.h`). On the movie: 46, all of them width-independent
     (`REP`/`SEP`, pushes and pulls, `RTL`/`JSR`/`JSL`, `SEI`, `LDY`
     against M).
   - Not a `check.sh` golden: the schedule is derived from someone else's
     movie.

## Rendering

Decided in `docs/video-design.md` once field sizes, palettes and sprite
counts are measured from the data (plan Phase 2).

### Garbage over the credits (found on the console 2026-11-28)

The owner's autoplay5 showed glyph-like garbage over the credits, changing
as they rolled; LoopyMSE showed it too (`ref/conlog/model-autoplay5`), the
SNES (the TASVideos encode) does not, and `vidcmp` over the movie was exact.

How it was found. The host's per-frame char uploads were well inside the
cartridge's queue (`host/lp_video_host.c` now counts them: at most 45 frames
of the movie over a PIPELINE half, all at screen loads). An `OAMDUMP=F`
build (`platform/lp_oamdump.c`) wrote the SNES sprite table, the staged
Loopy sprite state and what the VDP held into save RAM at game frame F,
and stopped there so a later LoopyMSE screenshot showed just that state;
`vidcmp` with `VID_OAMDUMP=F` writes the same from the host model and
`tools/oamdump_cmp.py` compares them. At frame 42986 the sprite tables,
the palette, every tile cell and every bitmap line matched; the frozen
picture still had the garbage; one register differed: LAYER_CTRL had
bitmap 2 (SNES BG3) on, where the host model had it off.

The cause. The cartridge draws BG3's wave row every frame (decision V1):
`Lines()` keeps the last two HDMA settings and, as play alternates between
them, lights BG3's lines that either one shows. The other slot was never
checked for being the last frame's setting, so on the credits (BG3 off)
the setting left from the play before the ending lit BG3 on its lines, and
bitmap 2 showed what BG3's memory held: the credits' glyph uploads and
leftovers. `vidcmp` runs with the SNES's strobe (`UM_WAVE_STEADY=0`), which
never takes that path. Now the union needs the other setting to have been
the last frame's and the current one to show BG3 somewhere (play's two
always do: the HUD), and a cached decision that used it is redone once it
stops holding. With the steady wave row over the movie, every frame from
36400 on (the ending, the credits, the spotlight) is now exact (before:
none of the credits), and play differs as before by the wave row only;
`verify.sh` with `UM_MOVIE` checks the first.
