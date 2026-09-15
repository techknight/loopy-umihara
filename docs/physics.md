# Player and fishing line

Addresses are SNES `BB:AAAA`; listing `build/phys.lst` from

    python tools/dis65816.py "<rom>" --entries tools/um_entries.txt \
        --entries tools/um_entries_phys.txt --out build/phys.lst \
        --report build/phys_routines.txt

Everything below is read from the code or from ROM tables. Lines marked
**verified** were checked against the attract demo on field `$27` with
`mesen/phys_trace.lua` (output in `ref/phys/`, screenshots in
`screenshots/phys/`); the numbers are in the Verification section.
"Open" marks what was not read far enough to port.

Units used throughout:

- **10.6**: 16-bit fixed point, 64 units per pixel. Player X is unsigned
  10.6 from the field's left edge; player Y is 10.6 with a `$4000` bias
  (pixel Y = `(Y >> 6) - $100`, `80:9E4F-9E5C`).
- **px**: the fishing line works in whole pixels (field coordinates, no
  bias).
- **biased**: `v ^ $8000`, used to make signed compares unsigned
  (`CMP` after `EOR #$8000`). A rest length stored as `$8000 + n` means `n`.
- **angle**: 10 bits, 1024 steps per turn, 0 = +X, `$100` = +Y (down),
  clockwise on screen (`80:8D00`).

## 1. Where the update runs

The field is played by **task 0** alone. The only writers of the task
stacks `$1E38+` and saved stack pointers `$1F00-$1F07` are reset
(`80:808D-80B3`) and the kernel switch itself, so tasks 1-3 stay idle during
play. The play loop's `JSR 80:86FC` (`80:8584`) is one field: setup
`80:86FC-8778`, then the per-frame loop **`80:877B-87DB`**, left when `$0202`
bit 15 is set (exit, death end, demo end).

Per frame, in order (`80:877B-87D2`), **verified** by exec callbacks on four
sampled frames (`ref/phys/order.txt`):

| # | Call | Role |
|---|------|------|
| 1 | `JSL 80:8178` | yield (NMI uploads enabled for it: `$0201` bit 7) |
| 2 | `80:E65C` | (open) |
| 3 | `INC $0250` | field frame counter |
| 4 | `80:EA95` | Start (`$0240` bit 12) during demo (`$0204` bit 9) → `$0202` bit 15 |
| 5 | `80:8B34` | pad source: live / demo playback / recording (`docs/disasm.md`) |
| 6 | `82:80C5` | field gimmicks: `82:80F3` then each gimmick slot's handler (below) |
| 7 | **`80:972F`** | **player update** (movement, jump, ladder, line pull, collision) |
| 8 | **`80:B25B`** | **camera** |
| 9 | `81:CBD0` | (open) |
| 10 | `81:9AA0` | actors (`docs/disasm.md`); their handlers call `81:8B82` too |
| 11 | `81:DA2E` | (open) |
| 12 | **`80:BEA2`** | **fishing line update** (cast, flight, hook, reel, solve) |
| 13 | `80:9036` | OAM builder start: `$027C = $60`, `$027E = $200`, `$0236 = 0` |
| 14 | `80:A4E1` | player sprite |
| 15 | `81:E72A`, `81:E770`, `82:8132` | other sprites (actors, gimmicks; open) |
| 16 | `80:9048` | hide unused OAM, set `$0236` |
| 17 | `80:B604` | line and lure sprites |
| 18 | `80:E990`, `80:E5D8`, `81:D298` | (open; HUD / timer area) |

Consequences for a port:

- The player reads the line's state (`$0600-$0608`, node array) as the
  **previous** frame left it; `80:A37C` (line pull) runs inside step 7.
- The camera follows the player's **new** position, before actors and the
  line move.
- The line update sees actors at their new positions (hooking, `80:C2D2`).
- The line's player end is written from the player's new pixel position in
  `80:C84B`.

## 2. Pad bits

After the kernel merge (Y→A `$0080`, X→B `$8000`, `docs/disasm.md`):

| Bit | Button | Use |
|-----|--------|-----|
| `$8000` | B (or X) | jump on **new press** (`$0244`, `80:9B4D`) |
| `$0080` | A (or Y) | new press casts (`80:BEAC`); **held** keeps the lure flying / hooked (`80:BEBF`, `80:C35F`, `80:C4E6`); released = retract |
| `$0800` | Up | ladder/door entry (`80:97C6`); line: lengthen (`80:C596`); cast direction |
| `$0400` | Down | crouch (`80:98E9`); ladder down; line: shorten (`80:C5AA`); cast direction |
| `$0200` | Left | walk/face left (`80:9A04`); cast direction |
| `$0100` | Right | walk/face right (`80:9A47`); cast direction |
| `$0020`/`$0010` | L / R | camera pan (`80:B283`) |
| `$1000` | Start | ends the demo (`80:EA99`) |

The player routine copies `$0240` → `$F8` and `$0244` → `$FA` at entry
(`80:9748-9750`); every later test in `80:972F` uses those copies (`$F9` is
the high byte). While `$0434` (knockback) runs they are zeroed
(`80:9761`).

## 3. Player object (`$0400`)

`80:972F` works on a copy: `$0400-$040A` → `$A0-$AA` (`80:9794-97AC`), and
writes `$A0-$AA` back at `80:9E29-9E41`, then derives pixel coordinates
(`80:9E43`). `$90 = $0400` is the object pointer for `81:D3A8` and friends.

### Layout

| Addr | Work | Size | Meaning | Evidence |
|------|------|------|---------|----------|
| `$0400` | `$A0` | 2 | state flags (table below) | |
| `$0402` | `$A2` | 2 | foot offset for collision (10.6), set by `81:8B82` on slopes | `81:8FB6`, `81:8FDE`, `80:941E` |
| `$0404` | `$A4` | 2 | X, unsigned 10.6 | `80:9E43` |
| `$0406` | `$A6` | 2 | Y, 10.6 + `$4000` | `80:9E4F` |
| `$0408` | `$A8` | 2 | X velocity, signed 10.6 per frame | `80:9B7F` |
| `$040A` | `$AA` | 2 | Y velocity, signed 10.6 per frame (+ = down) | `80:9830` |
| `$040C` | | 2 | pixel X = `$0404 >> 6` | `80:9E4C` |
| `$040E` | | 2 | pixel Y = `($0406 >> 6) - $100` | `80:9E5C` |
| `$0410`/`$0412` | | 2 | 6 / 10 at field start (open: box half-sizes?) | `80:90D1` |
| `$0420` | | 2 | animation frame (even; index into the sprite tables `80:9F3F`, `80:9FD9`, `80:A073`, `80:A10D`, `80:A1A7`, `80:A241`, `80:A2DB`) | `80:A616-A6B7` |
| `$0424` | | 2 | walk animation phase, `+= $82` per frame, wraps at `$0C00` | `80:9B23` |
| `$0426` | | 2 | crouch / landing counter | `80:98E9`, `80:98CF` |
| `$0428` | | 2 | air speed limit, `$20..$60` (from ground speed) | `80:9ACD`, `80:9888` |
| `$042A` | | 2 | accumulated upward line pull while crouched | `80:9C30` |
| `$042C`/`$042E` | | 2 | this frame's line pull (X, Y), signed 10.6 | `80:A43E` |
| `$0430` | | 2 | copy of Y velocity at entry | `80:97A4` |
| `$0432` | | 2 | lure-rod frame index (sprite) | `80:A603` |
| `$0434` | | 2 | knockback: low byte = frames, high byte = kind | `80:9752-9788` |
| `$0436` | | 2 | ledge-climb / ladder counter | `80:95FE-9616`, `80:9DB6` |
| `$0438` | | 2 | invulnerability frames, `DEC` per frame | `80:978A` |
| `$043A` | | 2 | exit-door sequence (low byte counts, high byte = exit index `$043B`) | `80:A82B`, `80:A84B` |
| `$043C` | | 2 | death sequence timer (high byte picks the path) | `80:AA00` |
| `$043E` | | 1 | death sub-state / exit bits | `80:AA3B` |
| `$043F` | | 1 | walk-release timer (8) | `80:99C8-99F9` |

`$0400` flags:

| Bit | Meaning | Evidence |
|-----|---------|----------|
| 15 | object active | `80:90B9` |
| 0 | facing left (set by Left, cleared by Right) | `80:9A29`, `80:9A6B` |
| 1 | on floor | set `80:9BE5`, cleared `80:9C5D` |
| 2 | walking animation | `80:9AF0`, `80:9B1E` |
| 4 | ladder top pose | `80:93E6` |
| 5 | ladder column parity | `80:92B2` |
| 6, 7 | slope under feet (from `81:8B82` result bits 6/7) | `80:9BDC`, `80:994E` |
| 8-10 | **kind** (0-7) of the floor cell (`81:8B82` result) | `80:9908` |
| 11 | on a ladder | `80:9288` |
| 12 | climbing up a ledge | `80:9DAF` |

### Entry dispatch (`80:972F`)

1. `$043A` ≠ 0 → `80:A84B` (exit-door sequence) and return.
2. `$043C` ≠ 0 → `80:AA00` (death sequence) and return.
3. Knockback `$0434` (`80:9752-9788`): if non-zero, pad copies are zeroed;
   if the high byte is non-zero `$0438 = $3C`. `DEC` low byte; when it
   reaches 0: high byte non-zero → `$0434 = $60` (continue as a plain
   timer); else `$0434 = 0`, sound `$1B` (`JSL 80:8968`), `$0426 = 8`.
4. `$0438` decrements if non-zero.
5. Copy to work cells. `$A0` bit 11 → `80:92C2` (ladder); bit 12 →
   `80:9521` (ledge climb). `$0436` decrements if non-zero.
6. **Ladder / door entry** (`80:97C6-982E`), only with Up or Down held, line
   state `$0608 & $E000 < $A000` (no lure flying or hooked) and `$0614 = 0`:
   probe Y = `$A6 + $C000` (Up) or `+ $C200` (Down); the map cell (below) at
   that row and at X, then X-1 column, must hold the special value 1
   (ladder) or 2 (door). Door needs Up and the floor bit. Both go to
   `80:94C7`, which aligns the player to the ladder column and enters the
   ladder (`80:9288`) or, for a door, `80:A7EA`.

### Gravity (`80:9830`)

`vy = min((vy ^ $8000) + $12, $8180) ^ $8000`: **gravity `$0012`** (0.28 px
per frame²) with a **terminal speed `$0180`** (6 px per frame). Applied every
frame, floor or not; the floor path resets it (below).

### Air control (`80:984D-98E6`, floor bit clear)

- `$043F = 0`; if `$0426 = $0F`, `$0428 = $60`.
- `x = vx ^ $8000`. Every fourth frame (`$0250 & 3 = 0`) x moves 1 toward
  `$8000` (drag).
- Left held: `lo = $8000 - $0428`; if `x ≥ lo`: `x = max(x - 4, lo)`.
- Otherwise Right held: `hi = $8001 + $0428`; if `x < hi`:
  `x = x + 4`, and if that is `≥ hi`, `x = hi - 1`.
- `vx = x ^ $8000`. `$0426 = min($0426 + 1, $0F)`;
  `$0420 = (($0426 >> 1) & $FFFE) + $2C`.

### Floor movement (`80:98E9-9B66`)

1. Down alone (`$F8 & $0F00 = $0400`): `$0426 = min($0426 + 1, 4)`;
   otherwise `$0426` decrements toward 0.
2. `k` = kind (`$A0` bits 8-10). Base speed `$84 = $0450[2k]` (conveyor,
   10.6). Flags `f = $0470[k]`. Acceleration `$80 = 8`, walk step `$86 =
   $10`.
3. If `f` bit 6 (slippery):
   - if `f` bit 2: when `$0406 + $0380 < $0BBC` (above the water surface)
     skip the rest of this step (normal traction); otherwise
     `$84 += $0BB8 << 6` (`80:9928-9947`);
   - if `f` bit 3 is clear and exactly one slope bit (6/7) is set, `vx += 3`
     (bit 7 clear) or `-3` (bit 7 set), kept only if the result stays
     within `$FF00..$0100` (`80:9949-9978`);
   - `$80 = 1`, `$86 = 4`.
4. `$0426 ≠ 0` → `$80 *= 2`; else `$0614 ≠ 0` → `$80 += $80 >> 1`.
5. Friction toward the conveyor: `x = (vx ^ $8000) - $84`; if `x ≥ $8000`:
   `x = max(x - $80, $8000)`, else `x = min(x + $80, $8000)` (both via the
   sign of the result, `80:999A-99B6`). `$82 = |x - $8000| * 3 / 2`
   (animation speed).
6. Up or Down held: if `$043F ≠ 0` walking is disabled (`$86 = 0`).
   Otherwise Left/Right held: `$043F` decrements toward 0; neither: `$043F =
   8` (`80:99C8-99F9`).
7. If `$FE` bit 15 (set by `80:94C7` this frame) skip walking.
   Left and `$86 ≠ 0`: `$82 = $80`; if `x ≥ $7FA0`: `x = max(x - $86,
   $7FA0)`. Unless `$0614 ≠ 0`, set facing left; if that changed the facing
   and `$0616 < $20`, `$0616 = (($0616 ^ $FE) + $12) & $1E` (rod angle
   mirrored). Right is the mirror with `$8061` / `$8060` (`80:9A47-9A84`).
   **Walk speed limit `$60`** (1.5 px per frame) relative to the conveyor.
8. Knockback (`$0434` both bytes non-zero, `80:9A87-9ABD`): `x = $8000`;
   when the low byte's bits 0-2 are clear, `x = $7F80` facing left /
   `$8080` facing right; otherwise `$7FF0` / `$8010`.
9. `vx = (x ^ $8000) + $84`. `$0428 = clamp(|vx|, $20, $60)`.
10. Animation (`80:9AE0-9B4A`): standing (`x = $8000` and no step or no
    Left/Right): bit 2 off, `$0420 = $2A`, or `$26`/`$28` while the cast
    timer `$061C` is running (`$061C ∉ {0, $20}`: `$28` when
    `$061C - 4 ≥ $19`, else `$26`). Walking: bit 2 on, `$0424 = ($0424 +
    $82)`, 0 at `$0C00`; `$0420 = high byte & $FE`. Crouch overrides:
    `$0420 = $0C` (`$0426 < 4`) or `$0E`.
11. **Jump** (`80:9B4D`): B newly pressed → `vy = $FF00` (−4 px per frame),
    `JSR 80:9EE0`; if `$FE` bit 15 and no Left/Right, `vx = 0`.

`80:9EE0` (jump / landing slope adjust): with `f = $0470[k] ^ $40`, return if
`f & $48`; if `f` bit 2 and `$0406 + $0380 < $0BBC` return; if `|vx + $80|
≤ $100` and exactly one slope bit is set: `vx = clamp(vx + ($40` or
`-$40), -$80, $80)` (bit 7 of `$A0` picks `-$40`; `80:9F19-9F3C`).

### Common tail (`80:9B69-9E43`)

1. `JSR 80:A37C` — line pull (section 5) adds `$042C/$042E` to `vx/vy`.
2. On the floor: `vy` in `0..$4F` becomes `$50` (unsigned compare, so an
   upward `vy` is kept; `80:9B6C`).
3. Clamp both `vx` and `vy` to `-$0180..$0180` (`80:9B7F-9BB1`).
4. `JSL 81:8B82` (move with collision, section 6). Result bit 0 (stuck in a
   wall) → `80:917E` (crushed).
5. `$A0 &= ~$07C0`. Result bit 15 (floor) and `vy ≥ 0` (`80:9BD2`):
   `$A6 |= $3F`, `vy = $12`, `$A0 |= result & $07C0`, floor bit on. On the
   landing frame only: `JSR 80:9EE0`; `$0420 = $2A`, or with Down held
   `$0420 = $0C`, `$0426 = 4` (else `$0426 = 0`); `$042A = 0`; if knockback
   low byte ≠ 0 and high byte = 0: `vy = -min(2·low + $40, $100)` when that
   is `≥ $80` (bounce).
6. Crouched on the floor (`$0426 ≠ 0`, `80:9C30`): `$042A =
   max($042A + $042E, $FA00)` when `$042E` is negative, else 0; `vy =
   (($042A << 3) >> 8) & $3F`.
7. No floor: leaving the floor clears bit 1, `$0420 = $2C`, `$0426 = 0`;
   with knockback high byte ≠ 0 `vx = -$20` (facing left) / `$20`.
8. Result bit 14 (ceiling) with `vy < 0`: `$A6 &= ~$3F`, `vy = 0`.
9. Result bits 12/13 (wall): during knockback bit 12 sets the facing;
   otherwise `vx = 0` and the **ledge grab** test runs (`80:9CC4-9DB9`,
   only when `vy ≥ 0`, `$0614 = 0`, `$0436 = 0`, no floor, Left/Right toward
   the wall, not Down): two `81:88CF` probes at `X = A4 - $1C1` (wall on the
   left) or `A4 + $0181` and `Y = A6 - $200` / `A6`, the cell's row mask
   `81:99C8`, the landing Y from `80:9E60[...]`, and two `81:89C0` body
   tests (at the new spot and `$0500` higher, `±$40` in X). Success sets
   bits 12 and 0 as the wall side, `$0436 = 0`.
10. `$20,X` (sprite attribute, open): during knockback
    `80:9DEB[(($34 >> 3) & $FF) mod 6]` (hardware divide `$4204/$4206`,
    remainder `$4216`), else `$40` (`vy ≥ 0`) or `$3E`.
11. `A6 ≥ $F800` → `80:9170` (fell out of the field).
12. Floor bit and kind flag bit 7 (`$0470[k]`) → `JSL 80:914E` (hazard).
13. `JSL 81:D3A8`: splash when crossing the water line `$0BBC/$0BBE`
    (sound `$0B`, actor 7 spawned through `81:CC76`, cooldown `$0BC8 = 10`).
14. Write back, derive `$040C/$040E`.

### Ladder (`80:9276`, `80:92C2-947E`) — summary, open for a port

Entry `80:94C7` sets `$FF` bit 7, snaps X to the ladder column
(`$84 & $3F` → `(col << 9) + $200`), and accepts only if the player is within
`$40` of it; `80:9276` clears velocity, sets bit 11, clears Y's low 6 bits
and finds the ladder's parity (bit 5). While on the ladder, Up/Down move by
`$C180`/`$BFC0` steps checked against cell value 1 (`80:92E9-936B`); the
frame comes from `80:9487` / `80:94A7`; Left/Right or leaving the ladder
drops through `81:89C0` / `81:8B82` checks (`80:93FA-947E`: jump off with
`vx = ±$40`).

### Ledge climb (`80:9521-96A7`) — summary, open for a port

Three-step probe with `81:8858` using offsets `80:96D2`; the climb is driven
by `$0436` (steps of `80:96AA` velocities, `± facing`) up to `$28`, frame
`$34 + ($0436 & $F8) >> 2`; `80:96FA` moves with `81:8B82` and reports
blocked moves.

### Deaths (`80:914E`, `80:9170`, `80:917E`, `80:91AB`, `80:AA00`)

`80:91AB` (only if `$043A | $043C = 0`): `$0608 |= $80` (line disabled),
`$0202 |= $0400`, `$0434 = 0`, `$043C = $3C`.

| Entry | Cause | Sets |
|-------|-------|------|
| `80:914E` | floor kind flag bit 7 | sound 5, `$043C = $003C`, `$0420 = $92`, `$043E = $80` |
| `80:9170` | Y ≥ `$F800` | `$043C = 3` |
| `80:917E` | `81:8B82` bit 0 | sound 6, `$043C = $013C`, `$043E = $20` |

`80:AA00` dispatches on `$043D`: 0, 3, 4 → `80:AB26` (fall with gravity
`$12`, cap `$180`, collision, frame counts from `80:ABFA`/`80:AC02`); 1 →
`80:AC0A` (crushed: measures free space with `81:8924`); `$FF` →
`80:AA32` (hop: `vy` from `$FF60`, `+8` per frame up to `$30`); 2 →
`80:AA28`. When the low byte runs out: `80:AAD0` spawns actor 0 at the
player (`81:CC72`), `$043C = $FF78`, `$040A = $FF60`, `$043E = 3`; the end
sets `$0202 |= $8000` (`80:AA28`).

### Exit door (`80:A7EA`, `80:A84B`)

`80:A7EA`: player snapped to the door cell (`$0406 = ((row & $3F) << 9) +
$40BF`, `$0404 = A4 + $100`); the door's index in the 4-entry list `$04C2`
goes to `$043B`; `$0202 |= $0400`; line disabled. `80:A84B` counts
`$043A`: sound 9 at `$18`, `$0A` at `$78`, palette steps every 8, at `$C0`
`$0202 |= $C000` (exit taken, `80:85C2` picks the next field by `$043B`).

## 4. Field map and collision

### Map

`$7E:4100 + row × 64 + column`, one byte per 8×8 cell, 64 columns
(512 px); rows start at pixel Y 0. `$7E:4000` holds the four rows above
(`81:8800` adds `$20` to Y). Built at field setup by `80:AF87` (decompressor
`80:8F34` into `$7E:4100`; `80:B15B` fills the edge copies `$7E:4000-40FF`,
`$7E:5100-51FF`).

Cell byte:

- bits 7-3: **shape** 0-23 (0 = empty);
- bits 2-0: **kind** 0-7, an index into the per-field tables `$0440`,
  `$0450`, `$0460`, `$0470`, `$0478`.
- A byte `1..7` (shape 0) is a marker scanned at setup (`80:B03A`):
  **1 = ladder**, **2 = door** (`80:97CD-982B`), 1-3 through
  `JSR (80:B082,X)`, 4-7 spawn field gimmicks (`JSL 82:8593`).

Shape tables (bank `$81`, 8 bytes per shape):

| Table | Index | Byte |
|-------|-------|------|
| `81:99C8` | `shape×8 + pixel row` | solid pixels of that row, bit 7 = column 0 |
| `81:9908` | `shape×8 + pixel column` | solid pixels of that column, bit n = row n |
| `81:8850` | pixel column | `$80 >> column` |
| `81:9302` | pixel row | `$FF << row` |
| `81:92E2` | shape | `$30` for 1-15 and 20-23, `$90` for 16-17, `$60` for 18-19 (slope class) |

Shapes read from `81:99C8`: 1-8 = bottom 1..8 rows solid (8 = full); 9-15 =
top 7..1 rows solid; 16-19 = floor slopes (2:1, e.g. 16 =
`00 00 00 00 03 0F 3F FF`); 20-23 = ceiling slopes.

### Kind tables (per field)

Cleared by `82:8037` (called from field setup `81:ED82`); filled by the
field's gimmick handlers (slots `$0670`, handler table `82:A75B` indexed by
the field record's bytes `$14..$1A`, `81:ED0C-ED4E`; handlers open).

| Table | Size | Meaning | Evidence |
|-------|------|---------|----------|
| `$0440[2k]` | word | vertical motion of kind-k cells, px per frame (moving floors) | `80:D3CC`, `80:D71B`, `80:C259` |
| `$0450[2k]` | word | horizontal speed, 10.6 (conveyors) | `80:990F`, `80:913B` |
| `$0460[2k]` | word | whole-pixel step from `$0450` this frame | `82:80FB-812D` |
| `$0470[k]` | byte | flags: bit 0 line cutter, 2 water current, 3 no slope nudge, 5 lure bounces off (not hookable), 6 slippery / also skips `82:80F3`, 7 hazard | `80:C8BB`, `80:992B`, `80:9949`, `80:C08B`, `80:9923`, `80:9E1F` |
| `$0478[k]` | byte | sub-pixel accumulator for `$0460` | `82:8112` |

`82:80F3`, per frame for k = 7..0 with `$0450[2k] ≠ 0` and flag bit 6
clear: `t = ($0450[2k] << 2) + $0478[k]`; `$0478[k] = t & $FF`;
`$0460[2k] = sign-extend(t >> 8)`.

### Pixel queries

| Routine | In | Out |
|---------|----|-----|
| `81:8800` | X, Y = pixel (Y may be `-$20..$1FF`) | A = non-zero if that pixel is solid |
| `81:8858` | same | same, and X = the cell byte (kind in bits 0-2) |
| `81:88A6` | X, Y pixel | A = cell byte |
| `81:88CF` | X, Y in 10.6 (Y biased) | A = solid pixel test |
| `81:8924` | X, Y 10.6 | 3-column span test with masks `81:89A8/89B0/89B8` |
| `81:89C0` | `$A4/$A6/$A2` | A = `$FFFF` if the 7-px-wide, 5-row body box overlaps solid (masks `81:8B4C`) |
| `81:8B82` | `$A4/$A6/$A8/$AA/$A2` | moves by the velocity with collision; A = `$CA` flags |

Clamping of Y ≥ `$200` / negative (`81:8805-8813`) keeps probes inside the
map's extra rows. All are pure table lookups; no hardware multiply.

### Move with collision (`81:8B82`)

Body reference point: `x0 = A4 - $1C0` (7 px), `y0 = A6 - $340 - A2`
(13 px). Target `x = x0 + vx`, clamped to `0..$7CBF` (sets `$CA` bit 13 at
the left edge, bit 12 at the right edge); target `y = y0 + vy`. It then
tests cells under the feet (rows at +`$40/$80/$C0/$100`, `81:906F` ORs
`81:9908` column masks across the body width), steps up slopes up to `$1B`
sub-rows (`81:8D47-8D7C`), searches floor height with `81:90E2` / `81:91E2`
bit-count tables, tests the ceiling with `81:9302`, and on a wall hit
(`81:9004`) re-runs the vertical part with X snapped to the cell edge
(`$CA` bits 12/13). Output: `A4 = x + $1C0`, `A6 = y + $340 + A2`, `A2` =
slope foot offset (`$40` flat), `$CA`:

| `$CA` bit | Meaning |
|-----------|---------|
| 15 | standing on floor (bits 8-10 = that cell's kind) |
| 14 | hit ceiling |
| 13 / 12 | wall on the left / right |
| 7 / 6 | slope (from `81:92E2`) |
| 0 | could not be placed (crushed); position unchanged |

The routine (`81:8B82-90D9`) was read but not reduced to pseudo-code; a port
should transcribe it instruction by instruction (open).

## 5. Fishing line

### Objects

**Line state** `$0600-$0631`:

| Addr | Size | Meaning | Evidence |
|------|------|---------|----------|
| `$0600` | 2 | offset of the last corner node: `$10 × n` (`$10..$E0`, so at most 14 corners) | `80:CBC9`, `80:BF88` |
| `$0602` | 2 | line length, px (sum of segment lengths) | `80:CAD5` |
| `$0604` | 2 | rest length, biased `$8000` | `80:BF7C`, `80:C5E7` |
| `$0606` | 1 | reel input repeat state | `80:C54C-C586` |
| `$0608` | 2 | line flags (below) | |
| `$060A` | 2 | diagonal flight fraction | `80:C28A` |
| `$060C` | 2 | hooked actor slot address (bit 15 = special object) | `80:C30E`, `80:C4FC` |
| `$060E` | 2 | pull scale when hooked to an actor (open: written by actors) | `80:A39C` |
| `$0610`/`$0612` | 2 | lure offset from the hooked actor, clamped to its box | `80:C452-C4B0` |
| `$0614` | 2 | (open) line-pose timer; blocks casting, ladders, turning | `80:97D9`, `80:A510`, `80:BF01` |
| `$0616` | 2 | rod angle (`0..$1E` even, `$20` = none) | `80:A57F-A5BD` |
| `$0618`/`$061A` | 2 | rod tip pixel position (sprite) | `80:A631`, `80:A672` |
| `$061C` | 2 | cast animation timer (1 at cast, counts to `$20`) | `80:BED5`, `80:C21A` |
| `$061E` | 2 | frames the rest length changed in a row | `80:C5EF` |
| `$0620` | 2 | over-stretch accumulator (breaks at `$40`) | `80:C61B` |
| `$0622-$062C` | 2 each | free lure after the line breaks: X, Y (12.4), vX, vY, angle, spin | `80:C6FE`, `80:C76A` |
| `$062E` | 2 | solver iteration budget (`$40`) | `80:C852` |
| `$0630` | 2 | pad at the cast press | `80:BEB9` |

`$0608` flags:

| Bit | Meaning | Evidence |
|-----|---------|----------|
| 15 | line out | `80:BF33` |
| 14 | lure hooked | `80:C098`, `80:C3E0` |
| 13 | lure flying | `80:BF33` |
| 12 | A held (copied from the pad every frame) | `80:BEB5`, `80:BEC8` |
| 11 | line broke, lure falling free | `80:BFCA` |
| 10 | lure on a moving floor | `80:D3C2` |
| 9 | line cut (a cutter cell, or lure rotation blocked) | `80:CBB6`, `80:DBCF` |
| 8 | lure left the map | `80:D58D` |
| 7 | line disabled (player dying / exiting) | `80:91B8`, `80:A834` |
| 2-0 | cast direction (0 = right, clockwise in 45° steps; `80:BE33`), later the lure's resting side | `80:BF33`, `80:D6CF` |

**Node array** `$0500 + $10·i`, i = 0..n+1 (n = `$0600 >> 4`):

- node 0: the lure body;
- node 1: the line's end on the lure, 12 px from node 0 in the lure's
  direction (`80:DB0C`: `node0 = node1 - 80:DC35[angle]`);
- nodes 2..n: corners the line wraps around;
- node n+1: the player's hand = (`$040C` − facing bit, `$040E`), rewritten
  at the start of every solve (`80:C860-C882`).

| Offset | Meaning |
|--------|---------|
| `+0`, `+2` | X, Y px |
| `+4`, `+6` | X, Y last frame (`80:CAB1`) |
| `+8` | flags: 15 = corner valid, 14 = moved this frame, 13 = winding side, 12 = corner orientation, 10-8 = kind of the corner cell, 7-6 (`$C0`) = corner being removed / attached; node 0's low byte = lure angle in 4-steps (`0..$FC`) |
| `+$A` | length px of the segment to node i+1 (`80:CA7B`); node 0 holds `$0C` |
| `+$C`, `+$E` | node 0: hook point; corners: pivot of the corner |

`$0602 = Σ node[i].+$A for i = 1..n` (**verified**, 345 of 346 frames).

### Per-frame line update (`80:BEA2`)

1. `$96 = S` (for the abort path `80:BE93`, which clears `$0608` except
   bit 12 and returns from the whole routine).
2. Bit 12 ← A held; a new A press also sets bit 12 and stores `$0630 =
   $0240`.
3. Bit 15 set → `80:C21A` (line out). Otherwise:
4. `$061C` runs its cast timer down (`$1C..4 → 4`, `≥ $1D → 1`, then −1).
5. **Cast** (`80:BEF9`) when bit 12 is set, `$0400 & $1800 = 0`, `$0614 = 0`,
   `$0434 < $50`, `$043A | $043C = 0`:
   - direction `d = 80:BE23[$0631 & $0F]` (dpad nibble R=1 L=2 D=4 U=8);
     `$FF` (none or Up+Down) → facing: 4 left, 0 right;
   - `$0608 = $A000 | d`;
   - lure start: `x = $040C − facing + 80:BE53[4d]`, `y = $040E +
     80:BE55[4d]` into nodes 0 and 1 (and their `+$C/+$E`);
   - `$0508 = (4d << 3) ^ $80`, `$060A = $80`, `$0604 = $8000`, `$0602 =
     0`, `$0600 = $10`, `$0606 = $060C = $060E = $0616 = $061E = $0620 =
     $062A = 0`, `$061C = 1`;
   - sound 4; `JSR 80:C84B`; `$0604 = $0602 ^ $8000`; `JSR 80:BFBB`.
6. `80:BFBB` (common): if bit 9 → clear bit 9, set bit 11, `JSR 80:C6FE`
   (launch the free lure), sound 3, carry set.

Line out (`80:C21A`): `$061C` counts up to `$20`. Then by state:

**Flying** (bit 13, `80:C235`):

1. If the lure is inside a solid pixel, push it by `$0440[kind]` up to 7
   times, else abort.
2. Steps this frame: 4 of one pixel along `80:BE33[d]`; diagonal
   directions (bit 0 of d): `$060A -= $D4`, 3 steps on a borrow (`$060A +=
   $100`), else 2 (`80:C27C-C297`). **Verified**: 4 px per frame on 25
   orthogonal frames.
3. Each step: X ≥ `$200` → `80:C3C9` (off-map: end); solid pixel
   (`81:8858`) → `80:C3B3`: kind flag bit 5 → sound 1, stop; else **hook**
   (`80:C3C9`): bit 14, `$050C/$050E = lure + 80:BE33[d]`, clear `$0508`
   kind bits, `JSR 80:C84B`, `$0604 = $0602 ^ $8000`, `JSR 80:BFBB`, kind
   bits from `81:88A6` at the hook point, sound 1.
4. After the steps: nearest of the 12 actor slots `$0800 + $2A·j` (active,
   bit 12 clear) by `(|$0C,X − x| + |$0E,X + $28,X − y|) · 16 + $18,X`; if
   within its half-box `$10,X`/`$12,X` → `80:C446` hook onto the actor
   (`$18,X = $FFFF`, offsets `$0610/$0612` clamped to the box bytes at
   `81:000C,[$1A,X]`, sound 2).
5. `JSR 80:C84B`; `$0604 = $0602 ^ $8000`; `80:BFBB`.
6. Keep flying only while A is held, bit 7 clear and **`$0602 < $68`
   (104 px, the cast range)**; else `80:C389` (release: actor slot `$18,X =
   $78`, `$00,X &= $EF3F`; clear bits 13-14).

**Hooked** (bit 14, `80:C4E6`):

1. A released or bit 7 → `80:C378` (release).
2. Hooked on an actor: lure = actor position + `$0610/$0612` (special object
   with `$060C` bit 15: position `(v >> 3 & $1FFF) + 8`, released if that
   pixel is solid).
3. **Reel** (`80:C54C-C5F7`). `c = (pad high byte << 1) | facing`; the
   5-bit `c` is compared with `$0606`:
   - changed → `$0606 = c`, no step this frame;
   - same, `$0606 < $80` → `$0606 += $20`, no step (4 frames of delay);
   - same, `$0606 ≥ $80` → `$0606 += $20` unless that carries; step with
     `x = old $0606 & $E0` … (step size below).
   Step: Up (`c & $1E = $10`): `r = $0604 + 2` (`+1` when `x = $A0`),
   capped at **`$8068`** (104 px). Down (`$08`): `r = $0604 − 2` (`−1` when
   `x = $A0`). If `r < $8000` and `$060C ≤ 0`, `r = $8000` (`80:C5B6-C5C2`).
   Otherwise `s = r − $0602` (`80:C5C4-C5E3`): `s ≥ $7FF8` (rest at least
   length − 8) → keep `r`; `s < $7FE8` → cancel (keep `$0604`);
   `$7FE8 ≤ s < $7FF8` → keep `r` in the air, `r + 1` on the floor.
   A change of `$0604` counts `$061E`, no change clears it.
   **Verified**: Down+A −2 on 36 frames and −1 on 2; Up+A +2 on 24 and +1 on
   1; A alone never changes `$0604` (165 frames).
4. `JSR 80:C84B`, `80:BFBB`; bit 9 (cut) → bit 11, `JSR 80:C6DD` (drop the
   lure straight down).
5. **Break** (`80:C61B`): `e = $0602 − rest`; if `e ≥ $3C`: `$0620 += e −
   $3C`, and at `$0620 ≥ $40` the line breaks (bit 11, sound 3,
   `80:C6FE`); otherwise `$0620 = 0`.
6. Node 1's kind has flag bit 5 → release.

**Retracting** (bits 13-14 clear, `80:C0D7`): `$0602 -= 8` (gone when
negative, `80:C0CA`). The 8 px come off node 1's segment (`$051A`); when a
segment is used up its node is removed and the rest shifted down
(`80:C0FA-C165`). With A held again, no bit `$1900`, not on a ladder, node
1's kind not flag 5 and `$051A ≥ 2`: if a node was removed this frame the
lure re-hooks at that corner (`80:BFDC`), otherwise it keeps retracting.
Else the lure moves toward the next node in proportion
(`80:C667`: `(d·2 × ($051A >> 1))` by Mode 7 multiply, then `÷ $8E` with
round-to-nearest by hardware divide), and node 0's angle is recomputed with
`80:8D00` (`80:C1A6-C205`).

**Free lure** (bit 11, `80:C76A`, drawn from `80:B604`): 12.4 position
`$0622/$0624`; `vy += 5` per frame up to `$60`; spin `$062C` decays by 1
toward 0 and adds to the angle `$062A`; removed below pixel Y `$220`.
`80:C6FE` launches it along the last segment (`81:8000` sine/cosine,
`>> 3 − $1000`), spin `±$30`; `80:C6DD` drops it with `vx = ±$18`,
`vy = −$40`.

### Line pull on the player (`80:A37C`, inside the player update)

Only when `$0608 ≥ $C000` (out and hooked) and
`e = ($0602 − $0604) ^ $8000` is positive (stretched); otherwise `$042C =
$042E = 0`.

1. Hooked on an actor with `$060C > 0`: `e = (e + ((($060E + 8) >> 4) ·
   e) >> 7) >> 1`, using `$4202/$4203` (8×8 unsigned) and reading `$4216`
   after two `NOP`s.
2. Direction: from the player node to node n
   (`dx = node_n.x − node_{n+1}.x`, `dy = node_n.y − node_{n+1}.y`, using
   last frame's node n+1), angle `a = 80:8D00(dx, dy)`; `(sin, cos) =
   80:8F18(a)`.
3. On the floor and walking (bits 1 and 2) with Left or Right held against
   the sign of cos: `e = e/4 + e/8` (`80:A3E9-A402`).
4. `e = min(e, $1E)`.
5. `$042C = round(cos · e / 256)`, `$042E = round(sin · e / 256)` by Mode 7
   multiply (below); `vx += $042C`, `vy += $042E`.

**Verified**: 217 of 221 hooked, stretched frames give exactly `$042C/$042E`
(the 4 misses are one grounded frame with Left/Right held and three frames
where node n moved the same frame; open).

### Line solver (`80:C84B`)

Called after every change of the lure or the rest length. Order:

1. `$062E = $40` (iteration budget; running out aborts through
   `80:C847` → `80:BE93`).
2. Player node n+1 = hand position; bit 14 of its flags if it moved.
3. `80:D391`: lure on moving floors (`$0440`), push-out of a lure inside
   a wall (`81:8800` / `81:8858` probes, `80:D56C`/`80:D574` offsets),
   wall-slide of an unhooked lure (`80:D5AB-D5E1` jump table `80:D5A3`),
   off-map (bit 8); lure side into `$0608` bits 0-2.
4. `80:D6EA-D9F9`, nodes n..0: corners on moving floors follow
   `$0440[kind]`; a corner whose pixel became solid is pushed out by ±1 px
   up to the budget; a corner whose pivot is free again is removed (the array
   shifted down, `$0600 -= $10` or `$20`).
5. `80:DA07-DC34`: lure orientation. Not hooked: rotate `$0508` by up to 3
   steps of 4 toward the line's direction (`80:8D00` of node 1 → node 2,
   `+8 >> 2`), each step checked with `80:D2FF` (lure outline probes
   `80:D37D`, `80:DDE9`); blocked with a changed cell → bit 9 (cut).
   Hooked: turn so the lure does not cross the wall (`80:DA19-DAD0`,
   cross product `80:DD35`).
6. `80:C887-CA50`, for each segment from node 1: if either end moved,
   `80:DDE9` traces the segment through the map (Bresenham over the
   `81:9908` column masks, cells via `80:E29E` / `80:E300`, octant jump
   table `80:DE57`). Blocked:
   - `80:CC20` finds the corner (winding side from `80:D19E` cross product,
     wall walk `80:CCDB`/`80:CD45`/`80:CDCF`/`80:CE36` chosen by
     `80:D186`, edge tables `80:CE86`/`80:CF0D`, corner offsets
     `80:D156`/`80:D15E`/`80:D16E`/`80:D176`, octant order `80:D196`);
   - the corner cell's kind has flag bit 0 → `80:CB82` (cut: nodes after it
     dropped, bit 9);
   - else `80:CBC9` inserts a node (fails at `$0600 ≥ $E0`).
   Unwrap: `80:CB06` (jump table `80:CB4B`) and `80:C976-C9EA` compare the
   sign of the cross product `(p_{i+1} − p_{i−1}) × (p_i − p_{i−1})`
   (hardware multiply of the low bytes, signs applied by hand) with the
   corner's winding bit 13; opposite → the node is removed (`80:C9ED`).
7. `80:CA53`: segment lengths `80:8C30` for moved segments.
8. `80:CA97-CAED`: copy positions to `+4/+6`, clear moved bits, node 0
   length `$0C`, `$0602` = sum.

Steps 3-6 were read for structure; a port must transcribe
`80:C84B-80:E31F` directly (open).

### Math routines

`80:8C30` — **distance** (octagonal): `M = max(|dx|,|dy|)`, `m = min`.
`$4204/$4205 = m·128` (16-bit), `$4206 = M` (low byte); `$4202 = M`;
`q = $4214` (low byte, X 8-bit); `$4203 = 80:8C7C[q]` (written with a 16-bit
`STA`, which also overwrites `$4204`); result
`= ((M·256 + M·80:8C7C[q]) >> 8) & $1FF`. The table is
`256·(sqrt(1 + (q/128)²) − 1)` in shape. **Verified**: equals node `+$A` on
99 of 99 segments.

`80:8D00` — **angle** of (X = dx, Y = dy), 10 bits. Each octant divides
`(small << 8) / large` with `$4204/$4206` (`STX/STY $4206` in 16-bit mode
also write `$4207`), reads `$4214` after a delay (`JSR 80:8CFD` = two
`NOP`s, or `PHA/NOP/PLA`), and looks up `t = 80:8E05[q]` (256 bytes,
`0..$7F` = 0°..45°):

| dx | dy | `|dy| < |dx|` | `|dy| ≥ |dx|` |
|----|----|---------------|---------------|
| ≥0 | ≥0 | `t(dy/dx)` | `$100 − t(dx/dy)` |
| <0 | ≥0 | `$200 − t(dy/dx)` | `$100 + t(dx/dy)` |
| <0 | <0 | `$200 + t(dy/dx)` | `$300 − t(dx/dy)` |
| ≥0 | <0 | `$400 − t(dy/dx)` (mod `$400`) | `$300 + t(dx/dy)` |

(`$FF − t + 1` in the code; exact byte arithmetic at `80:8D25-8E04`.)

`80:8F18` — **sine/cosine**: `Y = 81:8000[(a·2) & $7FE]`,
`X = 81:8000[(a·2 + $200) & $7FE]`; the 512-word table holds
`512·sin(2πi/1024)` (`81:8000 = 0, 3, 6, 9 …`, `81:8200 = $200`). Callers:
`80:A3DB`, `80:C714`, `81:9CDD`, `81:EA4A`.

### Hardware arithmetic used by the player and line

| Where | Registers | Operands | Read |
|-------|-----------|----------|------|
| `80:8C4F-8C71` | `$4204/5 ÷ $4206` then `$4202 × $4203` | 16/8 unsigned; 8×8 unsigned | `$4214` low byte after 3 instructions; `$4216` word |
| `80:8D11` … | `$4204/5 ÷ $4206` | `(n << 8)` / 8-bit | `$4214` after 2 `NOP`s |
| `80:9DCE` | `$4204 ÷ $4206` | byte / 6 | remainder `$4216` |
| `80:A3A9-A3B5` | `$4202 × $4203` | 8×8 unsigned | `$4216` after 2 `NOP`s |
| `80:A40F-A43A` | Mode 7 `$211B` (twice: low, high) × `$211C` | 16-bit signed × 8-bit signed | `$2135/$2136` as a word, `+1` if `$2134` bit 7 (round) |
| `80:C667-C69A` | Mode 7 `$211B` × `$211C` | `(d·2)` low/high × `$051A >> 1` | `$2134` word, `$2135` word, `$2136` + sign fill when `$051A` is odd |
| `80:C69C-C6DC` | `$4204/5 ÷ $4206` | 16/8 | `$4214`, remainder `$4216` vs divisor/2 |
| `80:C995`, `80:C9CC` | `$4202/$4203` by one 16-bit `STA $4202` | low bytes of two differences | `$4216` after 2 `NOP`s |
| `80:D1EC-D232`, `80:DD92-DDDC` | `$4202`, `$4203` by 16-bit `STA` (also writes `$4204`) | 8×8 unsigned | `$4216` |
| `80:B68F`, `80:B720`, `80:B8E4-B928` | divide and Mode 7 | line sprite spacing | |

The field runs in BG mode 1, so the Mode 7 multiplier is always usable.

## 6. Camera (`80:B25B`)

State: `$0218`/`$021A` camera X/Y (10.6; Y without bias), `$0232`/`$0234`
pan counters, `$0210`/`$0212` pixel scroll, `$0214`/`$0216` = camera `&
$FFC0`.

Horizontal (`80:B264-B31D`):

1. `p = $024C`; if `$0202` bit 9 (open: look mode) the dpad Left/Right
   (`p >> 4 & $30`) also count as L/R.
2. `$0232 = clamp($0232 − 1 + (L or R held ? 2 : 0), 0, $2F)`.
3. `z = $0801`; if `$0232 − 7 ≥ 8`: `z = (($0232 − 7) << 8) + 1` and
   `$0218 += 80:B253[(p & $30) >> 3]` (`0, +$80, −$80, 0` for none, R, L,
   both).
4. `c = $2000 − (z >> 1) − 1`; `d = $0404 − $0218 − c`; if `d ≥ 0`:
   `d −= z`, and `d < 0` means no move. Move `= clamp(d, −$140, $140)`
   (5 px per frame).
5. `$0218 = clamp($0218 + move, 0, $4000)`; `$0214 = $0218 & $FFC0`;
   `$0210 = $0218 >> 6` (via `ASL ASL ADC #0 XBA`).

Vertical (`80:B320-B3D3`): the same with `$0234` (cap `$27`), Up/Down only in
look mode (index `(p & $0C00) >> 9`), centre `$5C00` against `$0406`, clamp
`0..$4800`, `$0212 = $021A >> 6`. When the scroll crosses an 8-px row,
`80:B3D8-B427` queues a two-row tilemap upload from `$7E:2000` (`80:8AA4`).

## 7. Sprites (order only)

`80:A4E1` draws the player (frame `$0420`, rod `$0616`/`$0432`) into OAM
`$1C20-$1C3B` and requests VRAM blocks `$0226`/`$0228`. `80:B604` draws the
line: nodes to screen, per-segment spacing by divide, dots written with
`80:B86E`/`80:BCB7` into up to 11 OAM entries (`$021E`), the lure at
`$1BE0`/`$1BE4` with frame `80:B56D[$0508]`. Details are graphics work, not
physics.

## Verification

`python tools/mesen_run.py mesen/phys_trace.lua` (no input, fresh save): the
demo's playback flag is set from frame **1897** until frame 3006 (1109
frames logged). Outputs: `ref/phys/phys_trace.txt` (player, line and camera cells
every frame), `ref/phys/nodes.txt` (node array while the line is out),
`ref/phys/order.txt`, 38 screenshots every 30 demo frames. The checks were
run with a scratch script reading ROM tables directly.

| Claim | Result |
|-------|--------|
| Frame order `80:8795-87D2` | 4 of 4 sampled frames; `80:A37C` and `80:C84B` appear only while the line is out |
| Position += velocity (in the air, not on a ladder or ledge, not hooked) | 155 of 164 frames; 9 misses are landing, ceiling or cast frames |
| Gravity `+$12` | `+$0012` on 147 frames in the air; 144 frames with no change were not classified |
| `80:8C30` segment length | 99 of 99 |
| `$0602 = Σ` node lengths | 345 of 346 |
| `80:A37C` pull | 217 of 221 |
| Reel step | Down+A: −2 ×36, −1 ×2, 0 ×46; Up+A: +2 ×24, +1 ×1, 0 ×15; A alone: 0 ×165 |
| Lure flight speed | 4 px per frame on 25 orthogonal frames |
| Cast direction | `$0608 = $A004` (left, facing left), `$A006` (Up), `$A007` (Up+Right) |

## Open

- The ledge-climb, ladder and death paths, `81:8B82` and the line solver
  (`80:C84B-80:E31F`) are summarised above, not yet in pseudo-code.
- `$0614`, `$060E`, `$0410/$0412`, `$20,X` of the player: writers not found.
- `$0202` bit 9 (camera look mode): who sets it.
- Field gimmick handlers (`82:A75B` table) that fill `$0440/$0450/$0470`.
- `81:CBD0`, `81:DA2E`, `81:E72A`, `81:E770`, `82:8132`, `80:E65C`,
  `80:E990`, `80:E5D8`, `81:D298` in the frame loop.
- The 4 pull misses and 1 length-sum miss.
- `tools/um_entries_phys.txt` entries (the `80:CC96` table targets with
  8-bit A) did not change the listing (still 18014 instructions); the
  correct decode of `80:CCDB-80:CE9x` was read from the ROM bytes. Why the
  tracer ignores them was not investigated.

## WRAM (for docs/wram.md)

| Address | Size | Meaning | Evidence |
|---------|------|---------|----------|
| `$0210`/`$0212` | 2 | BG1 scroll = camera `>> 6` | `80:B31D`, `80:B3D3` |
| `$0214`/`$0216` | 2 | camera X/Y `& $FFC0` | `80:B314`, `80:B3CA` |
| `$0218`/`$021A` | 2 | camera X/Y, 10.6 | `80:B30E`, `80:B3C4` |
| `$021E` | 2 | line dot sprites used | `80:B611`, `80:BCB7` |
| `$0232`/`$0234` | 2 | camera pan counters | `80:B29A`, `80:B34F` |
| `$0250` | 2 | frame counter in the field loop | `80:8792`, `80:9868` |
| `$027C`/`$027E` | 2 | OAM builder bounds | `80:9036` |
| `$0400` | 2 | player flags | `80:90B9`, `80:9E2D` |
| `$0402` | 2 | player foot offset | `81:8FB6` |
| `$0404`/`$0406` | 2 | player X (10.6) / Y (10.6 + `$4000`) | `80:9E35`, `80:9E39` |
| `$0408`/`$040A` | 2 | player velocity, 10.6 | `80:9E3D`, `80:9E41` |
| `$040C`/`$040E` | 2 | player pixel X / Y | `80:9E4C`, `80:9E5C` |
| `$0420` | 2 | player animation frame | `80:98E3` |
| `$0424` | 2 | walk animation phase | `80:9B31` |
| `$0426` | 2 | crouch / landing counter | `80:98D8` |
| `$0428` | 2 | air speed limit | `80:9ADD` |
| `$042A` | 2 | crouch line-pull accumulator | `80:9C4A` |
| `$042C`/`$042E` | 2 | line pull this frame | `80:A43E` |
| `$0434` | 2 | knockback timer/kind | `80:9767` |
| `$0436` | 2 | ledge/ladder counter | `80:9613` |
| `$0438` | 2 | invulnerability timer | `80:978F` |
| `$043A` | 2 | exit-door sequence; `$043B` exit index | `80:A82B` |
| `$043C` | 2 | death sequence timer | `80:91CD` |
| `$043E`/`$043F` | 1 | death sub-state / walk-release timer | `80:AAFD`, `80:99F6` |
| `$0440-$044F` | 2×8 | kind vertical speed, px | `82:8041`, `80:D3CC` |
| `$0450-$045F` | 2×8 | kind conveyor speed, 10.6 | `82:803E`, `80:990F` |
| `$0460-$046F` | 2×8 | kind conveyor whole-pixel step | `82:812D` |
| `$0470-$0477` | 1×8 | kind flags | `82:804E`, `80:C08B` |
| `$0478-$047F` | 1×8 | kind conveyor fraction | `82:811D` |
| `$04C2-$04C9` | 2×4 | door cells | `80:A818` |
| `$0500-$05EF` | 16×15 | line nodes | `80:C83A`, `80:C84B` |
| `$0600` | 2 | last corner node offset (`$10·n`) | `80:BF88`, `80:CA4D` |
| `$0602` | 2 | line length, px | `80:CAD5` |
| `$0604` | 2 | rest length, biased `$8000` | `80:C5EC` |
| `$0606` | 1 | reel repeat state | `80:C581` |
| `$0608` | 2 | line flags | `80:BF36` |
| `$060A` | 2 | diagonal flight fraction | `80:C297` |
| `$060C` | 2 | hooked actor | `80:C30E` |
| `$060E` | 2 | actor pull scale (open) | `80:A39C` |
| `$0610`/`$0612` | 2 | lure offset on actor | `80:C45B` |
| `$0614` | 2 | line pose timer (open) | `80:A510` |
| `$0616` | 2 | rod angle | `80:A5BD` |
| `$0618`/`$061A` | 2 | rod tip position | `80:A672`, `80:A631` |
| `$061C` | 2 | cast timer | `80:BF9A` |
| `$061E` | 2 | rest-length change run | `80:C5EF` |
| `$0620` | 2 | over-stretch accumulator | `80:C62E` |
| `$0622-$062C` | 2 each | free lure (pos 12.4, vel, angle, spin) | `80:C73B-C760` |
| `$062E` | 2 | solver budget | `80:C855` |
| `$0630` | 2 | pad at cast | `80:BEBC` |
| `$0660-$066F` | 2×8 | field gimmick ids (field record bytes `$14-$1A`) | `81:ED1D` |
| `$0670-$067F` | 2×8 | gimmick handler pointers (`82:A75B`) | `81:ED4E` |
| `$0BB8` | 2 | water current | `80:993B` |
| `$0BBC`/`$0BBE` | 2 | water surface Y (10.6 + `$4000`) | `81:ECCD`, `81:D3AC` |
| `$0BC8` | 2 | splash cooldown | `81:D3E5` |
| `$7E:4000-40FF` | | map rows above row 0 | `81:8835` |
| `$7E:4100-50FF` | 64/row | field map cells (shape << 3 | kind) | `80:AFB0`, `81:88C6` |
