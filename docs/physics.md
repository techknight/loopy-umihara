# Player and fishing line

Addresses are SNES `BB:AAAA`; listing `build/phys.lst` from

    python tools/dis65816.py "<rom>" --entries tools/um_entries.txt \
        --entries tools/um_entries_phys.txt --out build/phys.lst \
        --report build/phys_routines.txt

`tools/um_entries_phys.txt` changes nothing in that trace (18014
instructions with or without it, re-run into a scratch folder): its four
entries `80:CCDB`, `80:CD45`, `80:CDCF`, `80:CE36` (A 8-bit, X 16-bit)
are already reached through the jump table `80:CC99`, which
`tools/dis65816.py` enumerates at `80:CC96 JMP ($CC99,X)` with the widths
it has there (`SEP #$20` at `80:CC92`: M = 1, X = 0), so the tracer's
visited set (address, M, X) skips them. The garbage at `80:CCE6-80:CCEF`
comes from a second flow into `80:CCDC`: `80:CCD6 BMI 80:CCDC`, traced
with M = 0 because the tracer continues after `JSR 80:CCA1` with the
caller's widths; the listing keeps one decode per byte. The same table
enumeration takes the word at `80:CCA1` (code bytes `85 82`) as a 5th
target `80:8285`, which puts a bogus `sub_008285` (M = 1) over the NMI
code there (the listing's "length conflict at 808285" and "BRK hit at
808216" warnings). The census widths (`tools/um_widths.txt`: `80:CCDB-80:CD01`
ran with M = 1, X = 0) agree with the entries.

The later sections also cite `build/um.lst` (the canonical listing, traced
with more entry points; the decodes cited are the same) and linear decodes
of bytes the tracer did not reach. Two execution censuses are cited:
`tools/um_widths.txt` (address ranges and M/X widths, generated from a
census by `tools/widths_from_exec.py`; it held the first 3000 frames, the
same as `ref/exec_mx.txt`, when this was written, and was regenerated from
a longer census by the recompiler work on 2026-11-15) and
`ref/census-24k/exec_mx.txt` (24000 frames); "never ran in the census"
means the 24000-frame one unless stated.

Everything below is read from the code or from ROM tables. Lines marked
**verified** were checked against the attract demo on field `$27` with
`mesen/phys_trace.lua` (output in `ref/phys/`, screenshots in
`screenshots/phys/`), or with the other captures named where they are
used (outputs under `ref/re-physics/`); the numbers are in the
Verification section or next to the claim.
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
| 2 | `80:E65C` | water line timing: toggles `$0202` bit 0; odd frames `$0BC0 = $0A`, even frames `$0BC0 = 8`, V-IRQ line = water line, BG3 wave-row scroll and HDMA rows. Graphics only (below) |
| 3 | `INC $0250` | field frame counter |
| 4 | `80:EA95` | Start (`$0240` bit 12) during demo (`$0204` bit 9) → `$0202` bit 15; otherwise a new Start press pauses (`$0202` bit 9, loop inside, §6) |
| 5 | `80:8B34` | pad source: live / demo playback / recording (`docs/disasm.md`) |
| 6 | `82:80C5` | field gimmicks: `82:80F3` then each gimmick slot's handler (below) |
| 7 | **`80:972F`** | **player update** (movement, jump, ladder, line pull, collision) |
| 8 | **`80:B25B`** | **camera** |
| 9 | `81:CBD0` | enemy spawner: 64-frame average of the player's Y; per spawn group a cooldown and a *wave + load < limit* test that starts an appear effect in an actor slot (below) |
| 10 | `81:9AA0` | actors (`docs/disasm.md`); their handlers call `81:8B82` too |
| 11 | `81:DA2E` | second object list `$0A00` (12 slots of `$20`): thrown objects, drops and small creatures; each slot's handler, then contact with the player → knockback `80:91D4` (below) |
| 12 | **`80:BEA2`** | **fishing line update** (cast, flight, hook, reel, solve) |
| 13 | `80:9036` | OAM builder start: `$027C = $60`, `$027E = $200`, `$0236 = 0` |
| 14 | `80:A4E1` | player sprite |
| 15 | `81:E72A`, `81:E770`, `82:8132` | sprites: knockback stars and actors (`81:E72A`, per actor `81:E791`), `$0A00` objects (`81:E770`), gimmicks (`82:8132`, §4 "Field gimmicks") |
| 16 | `80:9048` | hide unused OAM, set `$0236` |
| 17 | `80:B604` | line and lure sprites |
| 18 | `80:E990`, `80:E5D8`, `81:D298` | time limit (count-down, time-out death) and the HUD time cells; water (splash cooldown, wave tiles, `$0BBE`, record `$1D` routine); spawn-wave phases (below) |

Consequences for a port:

- The player reads the line's state (`$0600-$0608`, node array) as the
  **previous** frame left it; `80:A37C` (line pull) runs inside step 7.
- The camera follows the player's **new** position, before actors and the
  line move.
- The line update sees actors at their new positions (hooking, `80:C2D2`).
- The line's player end is written from the player's new pixel position in
  `80:C84B`.
- A group spawn at step 9 runs its appear handler in the same frame's step
  10; the actor itself exists 45 frames later.
- `$0A00` objects created by actor handlers in step 10 get their first
  update in the same frame's step 11; their contact uses the player's new
  pixel position, and the knockback velocity takes effect in the next
  frame's player update.
- The time-out death is set at the end of a frame (step 18); the death
  sequence starts in the next player update.
- The waves step at step 18, so the spawner (step 9) uses the phases of
  the previous frame.
- In step 18 `80:E5D8` copies `$0BBC` to `$0BBE` before the field's water
  routine recomputes `$0BBC`, so during the next frame `$0BBE` is the
  surface one update older (`80:E5EA-E5F0`).

### Other per-frame calls

#### `80:E65C` — water line, IRQ brightness and wave row (step 2)

Confirms docs/disasm.md "IRQ", docs/gfx.md "HDMA, IRQ and the water line"
and docs/video-design.md §4/§6; the complete routine:

    $0202 ^= 1                                          80:E65C-E664
    if $0202 bit 0 (odd frame):                         80:E667-E668
        $0B8C = $1301, $0B8E = 0   (1 line $212C=$13, end)   80:E64C-E652
        $0BC0 = $0A; return                             80:E655-E65B
    $0BC0 = 8                                           80:E66A-E66D
    w = $0BB2 − $0212        (water line on screen)     80:E670-E677
    $4209 = w if w < $DF (unsigned) else $0106          80:E679-E681
    $0BAA = $5F − w;  $0BA8 = $0210 − $0BB0             80:E684-E694
    t = min(w − 8, $E0) (unsigned); n = t − $98         80:E697-E6AE
    if n > 0 (signed): entry (n lines, $13);            80:E6B1-E6BB
        k = min($E0 − (w − 8), 8)  (unsigned, w − 8 not clamped)   80:E6BC-E6CA
    else: k = n + 8                                     80:E6CC-E6CD
    if k > 0 (signed): entry (k lines, $17)             80:E6D0-E6DD
    entry (1 line, $13); 0 (end)                        80:E6DE-E6E3

Entries are written from `$0B8C` (`80:E697`), after the fixed 152-line head
of the channel-6 table, so a band that would start above line `$98` keeps
only its part below it (`k = t − $90`). `$4209` is written only on even
frames. `$0202` bit 0 is read nowhere else (every `$0202` access in
`build/gfx.lst`); field set-up clears `$0202` (`80:875C`) and later clears
every bit but bit 0 (`80:8768-876B`). Callers: the field loop `80:878D`,
the pause loop `80:EB59`, the ending `80:864E`. Nothing the player, line or
actors use is changed.

#### `81:CBD0` — enemy spawner (step 9)

State (set up by `81:CB6D` at `80:8721`, `81:9A88` at `80:8725`, `81:D270`
at `80:872D`):

| Cell | Meaning | Evidence |
|------|---------|----------|
| `$04A0[2i]` | group i cooldown, frames: `$3C + $1E·i` at set-up (60, 90, 120, 150), `$3C` after each spawn, `−1` per frame while non-zero | `81:CB92-CBB2`, `81:CC09-CC11`, `81:CC51-CC54` |
| `$04A8[2i]` | load of one live actor of group i (record byte `$0C+2i`) | `81:CB9C-CBA3`, `81:CC57`, `81:9C33` |
| `$04B0[2i]` | group i limit (record byte `$0D+2i`); 0 never spawns | `81:CBA6-CBAD`, `81:CC1F` |
| `$04B8-$04BE` | four wave phases (`81:D298` below) | `81:D27F-D294`, `81:D2C7-D32D` |
| `$04C0` | total load of live grouped actors | below |
| `$04DC` | spawner frame counter (0 at set-up) | `81:CB7D`, `81:CBD4` |
| `$04DE` | sum of the 16 samples in `$04E0` | `81:CB7A`, `81:CBE4-CBFA` |
| `$04E0-$04FF` | ring of 16 samples of `$0406 >> 4` | `81:CB84`, `81:CBE8`, `81:CBF4` |
| `$026B` | occupied actor slots | below |

Group i (0-3) belongs to actor slot i+1: its type is `$0482[2i]`, its
definition `$0492[2i]` (`81:CC04`, `81:CC36`).

`81:CB6D` (set-up): `$04DE = $0406 & $FFF0`, all 16 ring words `= ($0406 &
$FFF0) >> 4` (`81:CB74-CB89`), then the group cells from record bytes
`$0C-$13` (`81:CB8B-CBBC`). It runs before `80:AF87` places the player
(`80:B026` clears `$0406`, `80:B103` sets it), so the ring starts from the
`$0406` the previous field left (0 if no field has run since reset, which
clears WRAM, `80:8040-806D`). `$0406`'s writers are only player and loader
code (`80:9145`, `80:919C`, `80:A7F8`, `80:AAA1`, `80:ABBA`, `80:AC3C`,
`80:AC7B`, `80:B026`, `80:B103`; raw search of banks `$80-$82` for the
operand). The first spawn attempt (frame 61, after the 60-frame cooldown)
still has one stale sample in the sum; a port must reproduce the stale
value.

Per frame:

    $04DC += 1                                              81:CBD4
    if ($04DC & 3) == 0:                                    81:CBD7-CBDD
        k = ($04DC & $3C) >> 1                              81:CBDF-CBE3
        $04DE += ($0406 >> 4) − $04E0[k]; $04E0[k] = $0406 >> 4     81:CBE4-CBFA
    for i = 0..3 ($90 = 2i):                                81:CBFF-CC6F
        if $0482[2i] == 0: next                             81:CC04-CC07
        if $04A0[2i] ≠ 0: $04A0[2i] −= 1; next              81:CC09-CC11
        if wave($80·i) + $04C0 ≥ $04B0[2i] (unsigned): next 81:CC13-CC22
        $82 = i + 1                                         81:CC24-CC28
        81:CC76 with A = 0 (actor list entry 0); carry → next      81:CC2A-CC32
        new slot +$10 = def[$19], +$12 = def[$18]
            of slot i+1's definition $0492[2i]              81:CC34-CC4C
        $04A0[2i] = $3C; $04C0 += $04A8[2i]; sound request $0D     81:CC4F-CC64

`wave($80·i)` is `81:CBBF`: `A + (rot8($90) >> 2)` (= `$80·i` for `$90 =
2i`), then `81:D2C3` (`81:CBBF-CBCF`). A failed spawn leaves the cooldown
at 0, so the group retries every frame.

**Wave** `81:D2C3(a)`, 0..`$FF`, no state change; `S[j]` = the word at
`81:8000 + 4j` = `512·sin(2πj/512)` ("Math routines"), the products by
Mode 7 multiply (`$211B` twice, `$211C`; word `$2135` = product `>> 8`):

    j = ((p0 >> 7) + a) & $1FF               81:D2C7-D2D7   (XBA, ASL, ADC = rotate left 9)
    j = ((p1 >> 7) + (S[j]·$7F >> 8) + a) & $1FF   81:D2D8-D2F9
    j = ((p2 >> 7) + (S[j]·$60 >> 8) + a) & $1FF   81:D2FA-D31B
    j = ((p3 >> 7) + (S[j]·$38 >> 8) + a) & $1FF   81:D31C-D338
    return j < $100 ? j : $1FF − j           81:D33B-D345

with `p0..p3 = $04B8, $04BA, $04BC, $04BE`. Also called by `81:A37C` (an
actor handler).

**Slot allocation** `81:CC76`: `81:CCB4` takes the first of the 12 actor
slots (`$0800 + $2A·n`) with `+$00` bit 15 clear (none → carry), sets `$92`
= slot, clears `+$02 $08 $0A $0C $0E $18 $1C $20-$28`, `+$1E = A`, `+$1A =
$0490[2A]`, `+$10/$12 = def[$19]/def[$18]` (`81:CCB4-CD0B`); then the
definition's init `JSR (def+2)`, carry → fail; else `$026B += 1`
(`81:CC76-CC87`). `81:CC8A` (actor handlers, `81:AAAB`) is the same with
init `def+$16` and adds `$04A8[2($1E−1)]` to `$04C0` for `$1E` = 1-4
(`81:CC8A-CCB1`).

**Appear effect.** List entry 0 is actor type 1 (`81:ECE1`), definition
`81:D47C` (word `81:D3E9[2]`):

1. Init `81:CDF0`: `+$26 = $82`. `$82 = 0` (the death puff `80:AAD7` via
   `81:CC72`) → `+$00 = $B000`. Otherwise the init of slot `$82`'s
   definition runs on this slot (`JSR ($0002,X)`, carry → fail), its flags
   are kept in `+$24`, and `+$00 = $B000` (`81:CDF0-CE16`). Flag bit 13
   means no player contact (`81:9B91-9B9B`).
2. Handler `81:A033`: `+$1C += $50`; below `$0C00` return; below `$0D00`
   `+$1C −= $30` and return (`81:A035-A04D`). So on its 46th update (the
   first is in the spawn frame, step 10) it becomes the actor:
   `$A0 = +$24 & $F83D`, `+$1E = +$26 & $FF`, `+$1A = $0490[2·+$1E]`,
   `+$1C = +$24 = +$26 = 0` (`81:A04E-A067`).
3. `$A0` bit 15 clear → `$A0 = 0` (`81:A069-A06B`, `81:A09C-A09E`). Player
   within `$800` (32 px) in both X and Y → `81:9C1C`, `$A0 = 0`
   (`81:A06D-A089`, `81:A099`). Otherwise the definition's test at
   `def+4` (called after `PHK`, returns by `RTL`); A bit 0 set → `81:9C1C`,
   `$A0 = 0` (`81:A08B-A099`). A cleared `$A0` frees the slot through
   `81:9BF7` after the handler (`81:9AF3-9AF7`).

**The `def+4` tests.** `def+4` is the type's move routine, run here on the
appear slot's work copy: `$A2-$A6` as the type's init placed the actor
(`81:CE7A-CE86` for the inits through `81:CE49`, `81:CEF0-CEF8` through
`81:CEC1`), `$A8 = $AA = 0` (`81:CCB4-CD0B` cleared `+$08`/`+$0A` and these
inits do not set them, `81:CE17-CE3A`, `81:CEA0-CEBE`, `81:CFEC-D003`), so a
move by (0, 0) from where the actor was put 45 frames earlier. Only the
spawner makes an appear effect that reaches this test (`81:CC2A`, `$82` =
slot 1-4); the other makers of list entry 0, the death puff (`80:AAD2`)
and `81:C7C7-C7D3`, pass `$82 = 0`, whose `+$24` stays 0, so `81:A069`
frees them without a test. The spawner skips type 0 (`81:CC04`) and a
limit of 0 never spawns, which in the 49 records leaves types 4, 5, 9,
`$0D`, `$0F`, `$10` (`def+4` = `81:8B6C`: A = the `81:8B82` result, bit 0 =
no position within 2 px, §4 "Move with collision") and 6, 7, `$21`
(`81:930A`: A = `$DE`, bit 0 = the wall loop passed the old x, §4 "Second
mover"). For 24 of the 64 types of `81:D3E9` `def+4` is 0 (this `JSR`
would go to `81:0000`); none of them is one of those types. The move's work copy is
written back (`81:9AFA-9B0E`), so a surviving actor starts from the moved
position, and `81:8B6C` also puts the floor kind and slope bits in `$A0`.

`+$1D` (high byte of `+$1C`) is the sprite frame `81:E791` draws.

**Spawn position** `81:CD23` (used by the inits through `81:CE49`, which
`81:CE17`, `81:CE2F`, `81:CFEC` call, and by `81:CEC1`); with `o =
rot8($90) >> 2` (`$80·i` from the spawner):

    x = ($0404 + ((wave($80 + o) − $80) << 6)) & $FE00     81:CD25-CD39
    x ≥ $7E00 (unsigned) → fail                            81:CD3C-CD3F
    d = wave($100 + o) − $80                               81:CD43-CD4D
    y = ($04DE + (d << 6) − $4000) & $FE00, ≥ $8000 → 0 if bit 14 else $7E00,
        then + $4000                                       81:CD4F-CD74
    step = d < 0 ? (+$40 cells, +$200) : (−$40, −$200)    81:CD76-CD88
    c = cell of (x, y)                                     81:CD8A-CD9F
    10 tries: map[c] ≥ 8 and map[c − $40] = 0 → found      81:CDA0-CDB6
              c += step, y += step; c ≥ $1000 → fail        81:CDB8-CDCD
    found but |x − $0404| ≤ $C00 and |y − $0406| ≤ $C00 → fail   81:CDCE-CDED

So the place is a floor surface within ±128 px of the player in X, searched
from the player's 64-frame average height ±128 px toward that height, and
more than 48 px away in X or in Y (refused when both \|dx\| and \|dy\| are
at most `$C00`, 48 px: `81:CDD5-CDEA`, `ADC #$0C00; CMP #$1801`). `81:CE49` then puts the actor 20 px above it (`$06 =
y − $500`), `$AA = $180`, settles it with `81:89C0` and `81:8B82` (fail
unless result bit 15, floor) and faces it toward the player (bit 0 = `x ≥
$0404`) (`81:CE4E-CE9F`).

**Load `$04C0`.** 0 at set-up (`81:9A8F`). Added: spawn cells for slots
0-4, `$04A6[2·slot]` (`80:B12B-B137`); `81:CC5E`; `81:CCAA`. Subtracted
with floor 0: `81:9C22-9C3B` (`$04A8[2($1E−1)]` for `$1E` = 1-4), reached
from `81:9BF7` for every freed slot and from `81:9C1C` (`81:A099`,
`81:A0A1`, `81:A0A7`: an actor dying into a puff gets `+$1E = 0`, so it is
subtracted once). An appear effect removed at `81:A099` has already taken
its real `+$1E`, so it is subtracted twice (`81:9C1C`, then `81:9BF7`). A
spawn cell for slot 0 would add `$04A6` = group 3's cooldown word (`$96`
then, since `81:CB6D` runs first), but no field has one: a spawn cell is a
cell 2 or 3 followed by a byte k ≠ 0 (`80:B0B7`/`80:B0D0` → `80:B107`), its
slot k & 7 (`80:B116`), and in the 49 maps no cell 2 or 3 at any position
(aligned with the walk `80:B03A` or not) is followed by a non-zero byte
with k & 7 = 0. The object placements that run during the walk write only
0 and cells of shape 8 (`82:8177`, `82:81A7`, `82:86AF`, `82:92FB-9307`), so
they cannot make one (`tools/physcheck/spawn_slots.py`; docs/fields.md
"Spawn groups" says the same).

**`$026B`** = occupied actor slots: 0 at `81:9A8C`, `+1` at `81:CC83`,
`81:CCAD`, `81:CF62` (spawn cells, `81:CEFD`), `−1` at `81:9C18`; read at
`81:C753` (`= 1`).

#### `81:DA2E` — second object list `$0A00` (step 11)

Twelve slots `$0A00 + $20·n` (`$0A00-$0B7F`), cleared at set-up by
`81:D998` (`80:8729`). Per frame:

    for X = $0A00, step $20, 12 slots:                     81:DA32-DA4F
        if +$00 ≠ 0: $90 = X; JSR (word [+$16])            81:DA38-DA43

Slot fields (`81:DA04-DA2C`, `81:DAF9-DB1F`, `81:EABE-EAF7`):

| Offset | Meaning |
|--------|---------|
| `+$00` | flags: bit 15 live, bit 13 no player contact, bits 0-2 the actor slot whose sprite list it uses |
| `+$04`/`+$06` | X, Y (10.6; Y + `$4000`) |
| `+$08`/`+$0A` | velocity |
| `+$0C`/`+$0E` | pixel X `((X + $4000) >> 6) − $100`, pixel Y `(Y >> 6) − $100` |
| `+$10`/`+$12` | half-width / half-height, px (`def+5` / `def+4`) |
| `+$16` | definition (bank `$81`): `+0` handler, `+2` flags, `+4`/`+5` box |
| `+$18` | sprite word: high byte frame, bit 15 facing |
| `+$1A-$1E` | per-handler state |

Creation (each clears `+$02 $08 $0A $0C $0E $1A $1C $1E`,
`81:DA04-DA2D`): `81:D9AD` (flags low bits = `$80`), `81:D9DF` (low bits =
`$1E & 7` of the actor at `$90`), `81:D9C6` (free-slot search only); a slot
is free when `+$00` bit 15 is clear; none → carry.

Common tail `81:DAF9` (every handler below ends there):

    +$0C = ((+$04 + $4000) >> 6) − $100                    81:DAF9-DB09
    if +$06 ≥ $F800: +$00 = 0; return                      81:DB0B-DB12, 81:DAF4-DAF8
    +$0E = (+$06 >> 6) − $100                              81:DB15-DB1F
    if +$00 bit 13 clear
       and |+$0C − $040C| ≤ +$10 + $0410 and |+$0E − $040E| ≤ +$12 + $0412:
                                                           81:DB21-DB5A
        80:91D4(A = bit 0 = sign of +$08, Y = $60); +$00 = 0       81:DB5C-DB67

Each test is `(w + d) < 2w + 1` unsigned, as for actors, but without the
actor's `+$28` Y offset. `80:91D4` is the knockback start (§3).

Definitions (6 bytes, `81:D96E-D997`) and who creates them (callers by raw
search for `JSR`/the definition word):

| Def | Handler | Flags | Box | Created by |
|-----|---------|-------|-----|------------|
| `81:D96E` | `81:DA83` | `$8000` | 3, 3 | `81:A337` (`81:D9DF`, definition from the caller's data, word at `81:A2A8`) |
| `81:D974` | `81:DA6D` | `$8000` | 3, 3 | `81:A337` (words at `81:A1FD`, `81:A28D`) |
| `81:D97A` | `81:DBD3` | `$A000` | 0, 0 | `81:D169` = spawn-cell init (`def+$14`) of actor type `$16` (`81:D6C4`) |
| `81:D980` | `81:DD6D` | `$A000` | 0, 0 | `81:D179` = spawn-cell init of types `$17`, `$18` (`81:D6DA`, `81:D6F0`) |
| `81:D986` | `81:E2EB` | `$8000` | 6, 6 | `81:B51A` (word at `81:B41F`) |
| `81:D98C` | `81:E311` | `$8000` | 6, 6 | `81:B51A` (words at `81:B3FB`, `81:B407`, `81:B413`) |
| `81:D992` | `81:E6A3` | `$8000` | 6, 6 | `81:B64D`, `81:B7DB`, `81:B813` (`LDY #$D992`) |

The spawn-cell inits go through `81:D1C0`: flags low bits = the cell's
actor slot `$84`, `+$1A = $8000` when the cell's direction word `$80` has
bit 0 set, X = `(((cell + 1) & $3F) << 9) | $100`, Y = `(((cell + 1) &
$FC0) << 3) + $4100` (`81:D1C0-D1EE`). `81:D169` adds `+$1C = rnd & $FF`
(`81:D16F-D176`); `81:D179` sets `+$1A` bits 8-10 = the slot
(`81:D17F-D187`), `+$1C = (rnd & $3FF) + $F0`, `+$1E = $8001`
(`81:D189-D199`), `+$1A` bit 7 = priority bit 13 of the BG1 tilemap word
one row below the cell (`$7E:2080 + 2·cell`, `81:D19B-D1AD`), clears the
cell pair (`81:D1AF-D1B4`) and `$025C` (`81:D1BA`); rnd = `81:D346`.

Handlers, summarised:

- `81:DA6D` / `81:DA83`: bouncing thrown object. `+$0A = min(+$0A + $10,
  $100)`, `+$1A += 1` each frame at the cap (`81:DA91-DAA6`); move with map
  collision `81:97CA` (`81:DAA8-DAB4`); result `& $3000` → freed; result
  bit 15 → freed if `+$1A ≥ $0A`, else `+$1A = 0`, `+$0A = min(−+$0A + t0,
  t1)` (signed) with `(t0, t1)` = `($30, −$30)` (`81:DA83`, table
  `81:DA7B`) or `($10, −$60)` (`81:DA6D`, `81:DA7F`) (`81:DAB8-DAEE`).
  `81:DA83` also cycles `+$18` through `$0800-$0AFF` by `$60`
  (`81:DA52-DA6C`).
- `81:DBD3`: underwater swimmer, states `+$1A & 3` (`81:DBD7-DBE4`), timing
  from `81:D346`; drag `81:DD3C` (each velocity 8 closer to 0, not past it)
  in states 0 and 1 and in state 2 while `+$1C < 8` (`81:DBE6`, `81:DBF8`,
  `81:DC2F-DC36`); moves by `81:DB6B`: X wraps by `±$8800` outside
  `$8400-$FBFF`, `Y += ($0BBA << 5) + +$0A`, Y kept between `($0BB2 << 6) +
  $4100` (water surface + 4 px) and `$C400`, `+$0A = −(+$0A >> 1)`
  (arithmetic) on either bound (`81:DB6B-DBD0`). No player contact (flag
  bit 13).
- `81:DD6D`: a small flying creature that perches on marked map cells or
  on the player; state machine on `+$1A & 7` (below). No player contact.
- `81:E2EB`: `+$18 = min(+$18 + $10, $100)`, gravity `81:E2D5` (`+$0A =
  min(+$0A + $10, $100)`), position += velocity with no map collision
  (`81:E2EB-E30E`).
- `81:E311`: falls with gravity and `81:97CA`; on contact (result `&
  $F000`) it snaps to the surface (tables `81:E63B`, `81:E63D`, `81:E67B`)
  with `+$1A = $01xx`, then `+$1A += $100` per frame; at `$1000` it sets
  `+$1A = $800x`, `+$1E = $168`, `+$18 = $0300` and copies itself into a
  free slot (`81:D9C6`, `MVN` of `$20` bytes, copy's `+$1A ^= 6`)
  (`81:E311-E3B8`); from then on (`+$1A` bit 15) `+$18 += $80`, `$0700` →
  `$0400` (frames 4-6, `81:E3BB-E3C9`), then CRAWL below.
- `81:E6A3`: `+$18` cycles `$0B00-$0DFF` by `$40`; while falling (`+$1A`
  bit 15 clear) `+$1E −= 1`, freed at 0; gravity and `81:97CA`; on contact
  snaps like `81:E311`, `+$1A = $81xx` (low bits `81:E67B[...]`, `^ 6` when
  bit 2 was set, `81:E709-E71D`), `+$1E = $168` (`81:E6A3-E727`); then
  CRAWL.

**CRAWL** (`81:E3CB-E60C`, both handlers once `+$1A` bit 15 is set):
`+$1A` bits 0-1 = direction d (steps: words `81:E693 + 4d`, x then y:
(+$40, 0), (0, +$40), (−$40, 0), (0, −$40)), bit 2 = the turning side,
bit 8 = see RIDE, bit 14 = riding the line. `freed` = `81:DAF4` (`+$00 =
0`).

    if +$1A bit 14: goto RIDE                                  81:E3CB-E3D2
    +$1E −= 1; 0 → freed                                       81:E3D5-E3D7
    σ = +$1A bit 2 ? +1 : −1                                   81:E3D9-E3E0 ($86)
    try d+σ, d, d−σ, d−2σ, d−3σ, d−4σ (mod 4), in that order: the first
        whose point (+$04, +$06) + step is solid (81:88CF; a step making
        x negative counts as free) becomes d, +$08/+$0A = its step, and the
        point the new position; none → freed                 81:E3E2-E413, 81:E60D-E63A
    pixel x = 0 or ≥ $1FF, or pixel y ≥ $200 → freed           81:E421-E447
    if $0608 bit 15 and the pixel equals node i's +$C/+$E for a corner
       (flags bit 15) or, while hooked ($0608 ≥ $C000), node 0 (i = 0..n):
        +$1C = Σ node[0..i−1].+$A; +$1A = (+$1A & $FEFF) | $4000; +$1E = $50   81:E449-E4B3
    RIDE (81:E4C8):
      line not out → freed                                     81:E4C8-E4CB
      out, neither hooked nor flying ($0608 < $A000): the first frame sets
        +$1A bit 8; later frames +$1C −= 8, below 0 → freed    81:E4CD-E4E8
      +$1E ≠ 0: +$1E −= 1;  else +$1C += 1                     81:E4EA-E4F2
      if +$1C − 12 − $0602 ≥ 0 (bit 15 clear): JSL 80:91D4 with A = $0400 ^ 1,
         Y = $60 (knockback toward the player's back); freed   81:E4F4-E4FF, 81:E4B6-E4C5
      else the point +$1C px along the line from node 0: on segment i (the
         first whose running Σ of +$A passes it), between node i and node
         i+1, or the rod tip (80:B429/80:B44B[$0616] + $0618/$061A, x
         mirrored when facing left) for the last segment; per axis
         p = node_i + (Δ · r) / node[i].+$A, r = what is left of +$1C at
         segment i, Δ = end − node_i (Mode 7 product Δ·(r >> 1), doubled,
         + Δ when r is odd; quotient of |Δ·r| by $4204/$4206, sign put back);
         +$04/+$06 = p << 6 (+ $4000 for y)                    81:E501-E60A

So the creature walks on solid pixels (each step onto a solid pixel,
preferring to turn toward side σ) for `$168` frames; meeting a corner's
pivot or the hook point it climbs onto the line, waits `$50` frames, then
runs along it toward the player 1 px per frame and knocks the player back
on arrival. A line that is out but neither hooked nor flying (retracting)
shakes it off 8 px per frame. Read from the code only: no logged run
reached `81:E3BB-E63A` (the 24000-frame census has none of it).

**Point move `81:97CA`** (JSL, any widths; DB = `$81` inside; returns
16-bit with A = the result). A one-pixel point at the work copy `$A4`/`$A6`
(10.6, Y biased `$4000`) moved by `$A8`/`$AA`; `$A8`/`$AA` are not
written. Callers `81:DAB4`, `81:E32F`, `81:E6D4` (the handlers above),
`81:C643` (an actor handler) and the actor `def+4` routine `81:9748`,
which branches into it when `+$18 ≥ 0` (`81:974C-974E`) and, for a hooked
actor, calls it at `81:97A2` on the lure's point: from the lure
(`$0500/$0502`) to the actor's target plus the lure offset
`$0610/$0612`, the result taken back as the actor's position minus that
offset (`81:9750-97C1`).

    $8C = 0                                                81:97CF
    A4 += A8 (X);  $8E = A6;  A6 += AA (Y)                 81:97D1-97E2
    LOOP:                                                  81:97E3
      X ≥u $8000 → WALL                                    81:97E3-97E7 (x off the field)
      if !81:88CF(X, Y): return $8C                        81:97E9-97ED → 81:97C3
      -- floor candidate: up the pixel column to the top of the solid
      $80 = A6; n = 2                                      81:97F0-97F7
      do: t = 90E2[9908[shape8(b) | c]] & 7  (c = (A4 >> 6) & 7, b = the cell)   81:97F9-9817
          $80 = (($80 & $FE00) | t << 6) − 1               81:981A-9824 (last sub-pixel of the pixel above)
          if ($80 & $1FF) ≠ $1FF or !81:88CF(A4, $80): break    81:9826-9836 (t = 0: the cell above)
          n −= 1; if n = 0: $88 = $FFFF → CEIL              81:9838-9841
      $88 = ($8E − $80) + $7F80                            81:9843-984C (rise − 2 px, biased)
      CEIL: -- ceiling candidate: down to the bottom of the solid
      $82 = A6; n = 2                                      81:984F-9856
      do: h = 91E2[9908[shape8(b) | c]] & 7                81:9858-9876
          $82 = (($82 & $FE00) | h << 6) + $40             81:9879-9886 (top of the pixel below)
          if ($82 & $1FF) ≠ 0 or !81:88CF(A4, $82): break  81:9888-9895
          n −= 1; if n = 0: $8A = $FFFF → PICK              81:9897-98A0
      $8A = ($82 − $8E) + $7F80                            81:98A2-98AB (drop − 2 px, biased)
      PICK: $84 = |A8| ^ $8000                             81:98AD-98B8
      if $8A <u $88:  $8A ≥u $84 → WALL; else A6 = $82, return $8C | $4000   81:98BA-98BE, 81:98D1-98DF
      else:           $88 ≥u $84 → WALL; else A6 = $80, return $8C | $8000   81:98C0-98D0
    WALL:                                                  81:98E0
      A8 ≥ 0: A4 = (A4 & $FFC0) − 1, $8C = $1000           81:98E2-98F4 (one pixel left)
      A8 < 0: A4 = (A4 | $3F) + 1,   $8C = $2000           81:98F7-9905 (one pixel right)
      X = A4; Y = A6 (the target y again); goto LOOP

So a point that enters solid is put on the nearer of the solid's top
(within 2 cells up) and bottom (within 2 cells down), unless that is
`|A8|` + 2 px or more from its old y; then it is stepped back one pixel in
x and tried again. **Result bits**: 15 = put on top of solid (floor), 14 =
put below it (ceiling), 13 = stepped right (moving left: wall on the left),
12 = stepped left (`A8 ≥ 0`: wall on the right), 0 everywhere else: 0
means the point was free where it moved. `$8C` is stored, not OR'ed, so
only the last wall bit is kept, and 15/14 can come with it (`$9000` = stepped
left, then landed). Bits 0-11 are always 0. The wall loop has no counter: it
ends at the first x where the point is free or a candidate is accepted
(each step is one pixel; x off the field always steps).

**Creature `81:DD6D`** (definition `81:D980`, made by the spawn-cell init
`81:D179` of actor types `$17`, `$18`, table above). It perches on map
cells that hold its slot number (object markers 4-6, left in the map by
`80:B068` because that object slot is empty in every record with these
types) or on the player. `+$1A`: bits 0-2 state, bits 4-5 perch spot on
the player, bit 6 = the perch is on the player, bit 7 = the BG1 priority
bit of the perch (`81:D19B-D1AD`, `81:E08C-E0A5`; set on the player,
`81:E036-E03E`), which selects frames 3-5 (`+$18` base `$0300`,
`81:DD8B-DD94`), bits 8-10 = the slot number (`81:D17F-D187`), bit 15 =
facing. `rnd` = `81:D346`. Dispatch `JMP (81:DD7B + 2·(+$1A & 7))`:
0 and 5-7 `81:DD8B`, 1 `81:DEF7`, 2 `81:DECA`, 3 `81:DE6F`, 4 `81:DFDF`
(`81:DD6D-DD78`, table bytes `81:DD7B`).

    0 SIT (81:DD8B):
      +$1E −= 1; while negative the frame advances $40 per update mod $300
        (+$18 = frame + (+$1A bit 7 ? $300 : 0), facing = ~+$1A bit 15)   81:DD8B-DDCB
      (+$1E & $7FFF) = 0: +$1E = $805A (from 0: 90 frames of animation)
                          or rnd & $FF + $1E (from $8000: idle)         81:DDCD-DDE4
      on the player (+$1A bit 6): if ($0400 & $9806) = $8002 and ($0226 & $7FFF) = 0:
          (+$04, +$06) = 81:E299(spot)  else → TAKE OFF                81:DDE6-DE11
      +$1C −= 1; ≠ 0 → 81:DAF9                                          81:DE13-DE17
      TAKE OFF: +$08 = (rnd & $3F) − $20; +$0A = $FC00                  81:DE1A-DE2B
        from a cell: 81:E109(slot) (the marker goes back into the cell)  81:DE2D-DE3B
        from the player: $025C &= ~81:E2C7[spot]                         81:DE3D-DE46
      FLY: state 1; r = rnd; +$1E = ((r >> 8) & $7F) − $49; +$1C = (r & $3F) + $5A    81:DE49-DE6C
    1 FLY (81:DEF7): wing frames (+$18 − $5A0) & $1FF + $600; vy moves $20 toward
        +$1E << 4 (81:E130), vx 2 toward ±$60 by facing (81:E144); 81:E16C;
        +$1C −= 1 → 0: rnd <u $C000 → state 2, +$1C = $3C; else state 3,
        +$1C = +$1A & $8000                                              81:DEF7-DF5E
    2 GLIDE (81:DECA): frame $09; vx 2 toward ±$60; vy += $10 up to $200
        (81:E159); 81:E16C; +$1C −= 1 → 0: FLY                           81:DECA-DEF4
    3 TURN (81:DE6F): facing = sign of vx; vx 2 toward +$30 (+$1C bit 15) or −$30;
        vy += $10 up to $200; vx within 1 of it → state 2, +$1C = $1E   81:DE6F-DEC7
    4 LAND (81:DFDF): vx 1 toward 0 (0 becomes −1); vy += +$1E           81:DFDF-DFEF
      target on the player: (x, y) = 81:E299(spot); within $100 on both axes:
          spot already taken in $025C → FLY; else take it (TSB), state 0 with bit 7,
          position = (x, y), SETTLE                                       81:DFF1-E048
      target cell: c = cell of (+$04, +$06 − $4000) (negative → miss); b = cell[c]:
          b <u 8 and (b ^ slot) & 7 = 0: rnd <u $4000 → FLY; else state 0, bit 7 =
          BG1 priority bit of $7E:2080[2c], position = cell centre (& $FE00 | $100),
          81:E109(0) (marker cleared)                                     81:E04A-E0BE
      SETTLE: +$1C = (rnd & $3FF) + $F0; +$1E = $8001                    81:E0C1-E0D3
      miss: frame by the sign of +$1E; +$1C −= 1 → 0: FLY                81:E0D6-E106
    MOVE (states 1-4, 81:DF60): x = +$04 + +$08, wrapped by ∓$8800 when in
        $8400..$FBFF; +$06 += +$0A asr 4; +$06 < $3800 → $3800 with +$0A = $0800;
        +$06 ≥ ($0BB2 << 6) + $3800 (8 px above the water) → +$1E = $FFE0 and,
        unless in state 1 already, state 1 with +$1C = (rnd & $3F) + $5A;
        then 81:DAF9                                                     81:DF60-DFDC

`81:E16C` (perch search, states 1 and 2): only every 4th frame (`+$1C & 3
= 0`) and with `vx ≥ $5E` or `vx < −$5D`; it looks 38 px ahead (`x' = +$04
± $980`, negative → none). The player is taken when `81:E276` allows it
(`$0400 & $9806 = $8002`, `$0226 & $7FFF = 0`, the random spot `rnd & $C`
free in `$025C`) and the spot is within 4 px in x and 32 px in y;
otherwise the five cells of column `x'` from two rows above to two rows
below the creature's row are compared with its slot number (`$7E:4080 +
i` … `$7E:4180 + i`). A hit sets `+$1E = (d − 2·vy + $10) asr 5` (`d` = the
target's y − `+$06`; refused if not within ±`$30`), state 4, facing = sign
of vx, the spot bits, `+$1C = $28` (`81:E16C-E273`). `81:E299` (spot Y =
0, 4, 8, `$C`): `($0404 ± dx, $0406 + dy)` from the words at `81:E2B7`:
(−4, −22), (4, −8), (2, −21), (9, −4) px with the player facing left, x
negated facing right (`81:E299-E2B6`). `81:E109(a)` stores the byte `a` in
the map cell under `(+$04, +$06)` (`81:E109-E12F`). These are the
creature's only map writes: a marker byte 4-6 or 0 in a shape-0 cell, which the collision,
pixel and solver routines read as empty (shape 0); the ladder/door test
(`80:97CD-982B`) looks only for 1 and 2, and the slots of types `$17`/`$18`
are 4-6 in every record.

Callers of `81:DA2E`: `80:87AD`, the ending `80:866A`, `82:C8B1`,
`82:CCE2`.

#### `81:E72A` — knockback stars and actor sprites (step 15)

While `$0434 ≠ 0`, three sprites circle the player (`81:EA0B`: phase from
`$0250`, `$155` apart, radius index from `$0434`) (`81:E72E-E74E`); then
`81:E791` per live actor slot (`81:E751-E76D`).

`81:E791` (one actor's sprite): frame `(+$1D & $7F) + 1` and `+$00` bit 0
(facing) index the slot's list `$7E:8000[2·+$1E]`, drawn by `81:E811`
(`81:E7E2-E80E`). With `+$18 ≠ 0`, `def[$12] ≠ 1` and flag bit 14 clear it
draws frame 0 instead, adds stars when `def[$12] < 0` (`81:E9F9`), and
while `+$18 < $40` skips the frames with `+$18` bit 3 clear
(`81:E7A1-E7CE`). Its only state write: when `+$1D` bit 7 is set it
toggles `+$1D` bit 6 and draws only on frames where that bit becomes clear
(`81:E7D0-E7E1`).

#### `81:E770` — `$0A00` object sprites (step 15)

For each slot with bit 15 (`81:E774-E78E`): `81:EABE`, frame `rol(+$19)`
×4 into the list of actor slot `+$00 & 7` at `$7E:8000`
(`81:EABE-EAF7`). No state writes.

**The sprite lists `$7E:8000`.** Word `$7E:8000[2c]` is the offset (from
`$7E:8000`) of the frame list of entry c = 0-15 (`$7E:5460[2c]` non-zero:
the actor slots, then the object slots); a frame is 8 bytes, a piece-list
pointer and a count word for each facing (`81:E7F3-E809`, `81:EAE5-EAF6`).
They are written only at field set-up: `81:EC81` (field variables, called
by the play pass `80:855F` and the demo/field paths `80:889C`, `80:88D0`)
→ `81:ED87` → for each entry either a copy of an earlier entry's offset
when the graphics are shared (`81:EE3B-EE41`) or `81:F09A`, which builds
the frame list and the pieces from the definition's 24-bit pointer
(`def+8`, or the object structure's `+$0B`, `81:EE5D-EE84`) at offset `$96`
(`81:F0A0-F1FE`); a total of `$2FFD` or more hangs (`81:EE55-EE5A`). These
are the only long stores into `$7E:8000-$7E:AFFF` in the full listing (the
block moves into bank `$7E` were not all followed to their destination).

#### `80:E990` — time limit (step 18)

Set up by `80:E97B` (`$026D = $3C`, `$026E` = record word `$1F`,
`80:E97D-E98C`).

    $026D −= 1 (byte); ≠ 0 → HUD                           80:E992-E997
    $026D = $3C                                            80:E999-E99B
    if $0202 bit 10 (death or exit door running) → HUD     80:E9A0-E9A6
    if $0252 ≠ 0: $0252 −= 1                               80:E9A8-E9AD
    t = $026E (BCD, high byte minutes)
    if 0 < t < $0012: sound request $16                    80:E9B0-E9C4
    elif t = $0031 or t = $0021: sound request $17         80:E9C6-E9D3
    $026E = t − 1 (SED, 16-bit)                            80:E9D9-E9E2
    if low byte = $99:                                     80:E9E5-E9EB
        $026E = (high byte, $59)    (m:99 → m:59)          80:E9ED-E9F0
        if ≥ $9900 (it was 0:00): $026E = 0; JSL 80:914E   80:E9F3-E9FB
    HUD, every frame:                                      80:E9FF-EA62
        $0318 = $90 | minutes, $031C = $90 | tens, $031E = $90 | units
        $031A = $9B (colon) if $026D ≥ $1E, else 0
        $0319/$031B/$031D/$031F = $34 if $026E < $0031, else $30

So the time drops once per 60 game frames (lag frames do not count; the
pause loop does not call it), is frozen while `$0202` bit 10 is set, beeps
(`$16`) on each of the last 11 ticks and (`$17`) at 0:30 and 0:20, and one
second after showing 0:00 kills the player through `80:914E` — the same
entry as a hazard floor (§3 "Deaths"). The time cells are the 4 words the
NMI copies to BG3 `$05B8` (`80:836F-837B`); `$34` selects palette 5
instead of 4 for the last 30 seconds. Also called by the ending
(`80:8684`).

#### `80:E5D8` — water per frame (step 18)

    JSL 81:D39D: if $0BC8 ≠ 0: $0BC8 −= 1   (splash cooldown)   81:D39D-D3A7
    80:E730: wave tiles (below)                                 80:E5DC
    $0BBE = $0BBC                                               80:E5EA-E5ED
    jump to record word $1D (pushed − 1, RTS)                   80:E5E1-E5F0

`80:E730` (set up by `80:E5CB` in `80:E501`: `$0BC8 = 0`, `80:E706`, one
call): `$0BC2` starts at `$FFFF` (`80:E708-E70B`), `$0BC4` / `$0BC6` from
the theme's entry at `80:E6E6 + 4t` (t = record byte 3 `& 7`; word source,
byte bank, byte `(rate / 4) << 4 | frame count`; `$0BC4 = rate`, `$0BC6 =
frame count << 8`) (`80:E70E-E72C`):

    old = $0BC2; $0BC2 += $0BC4; high byte unchanged → return     80:E732-E743
    if $0BC2 ≥ $0BC6: $0BC2 &= $FF; $0BB0 += $10                 80:E745-E75A
    queue $40 bytes from bank:(source + (($0BC2 & $FF00) >> 2))
        to VRAM word $0540 (BG3 tiles $A8-$AB) via 80:8AA4      80:E75D-E787

Themes 0-3: `$9C:9CDC`, `$0BC4 = $14`, `$0BC6 = $0400` (4 frames of 12.8
game frames); themes 4-7: `$9C:934E`, `$20`, `$0600` (6 frames of 8)
(bytes `80:E6E6-E705`). Graphics only, but it also moves the wave row's
offset `$0BB0` (read only by `80:E691`).

Record word `$1D` (49 records: `$E602` or `$E603`):

- `$E602`: `RTS` — still water, nothing changes.
- `$E603` (moving water):

      h = $0BB6 + asr5(word 81:8000[2·(($0250·8) & $3FF)])   80:E60F-E629
      $0BBA = h − $0BB2; $0BB2 = h                          80:E62C-E62F, 80:E629
      $0BB8 = 1; $0BB0 += 1                                 80:E632-E638
      $0BBC = (h << 6) + $4000                              80:E63B-E648

  so the surface swings ±16 px around the record height with a 128-frame
  period (`80:8F0C` returns `512·sin(2πa/1024)`; `LSR` ×5, `EOR/SBC #$400`
  is the arithmetic shift). `$0BB8 = 1` is the current the floor movement
  adds for kind flag 2 below the surface (`80:9928-9947`); it stays 0 on
  still water (`81:ECD9`). The copy of `$0BB0` to `$80` at `80:E605-E608`
  is not read by `80:E603`.

`80:E5F1-E601` (every 4th frame `$0BB8 = 1`, `$0BB0 += 1`) is a third
variant no record uses (no `$E5F1` word in banks `$80-$82`).

#### `81:D298` — wave phases (step 18)

    $04B8 += $44; $04BA += $36; $04BC += $54; $04BE += $90      81:D298-D2C2

Seeded at field set-up by `81:D270`: `$023C = $025B & $FF` (field number),
then `$04B8`, `$04BA`, `$04BC`, `$04BE` = four draws of `81:D346`
(`81:D270-D297`). `81:D346` is the `81:D361` generator (docs/disasm.md
"Random numbers") on `$023C` instead of `$023E` (`81:D346-D360`); the
spawn-cell inits (`81:D16F`, `81:D189`) and the `$0A00` handlers
(`81:DBF1`, `81:DC8A`, `81:DCA7`, `81:DCCB`, `81:DCF9`, `81:DD17`, …) draw
from it too, so the waves are fixed per field. Also called by the ending
(`80:86C7`).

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
| `$0402` | `$A2` | 2 | foot offset (10.6), written by `81:8B82` on every call: 0 on a floor with neither or both slope bits (flat floor) and with result bit 0; `$40` with no floor; on a floor with one slope bit `min(e, 3) << 6`, `e` = px from the contact row down to the floor in the centre column, or `$80` when that column is empty in the floor cell row and the one below. It shifts only the reported `A6` (`A6 = y + $340 + A2`, the next call subtracts it), not the collision body (§4 "Move with collision") | `81:8BC8`, `81:8BB9`, `81:8FB3-8FC7`, `81:8FDE-8FE1`, `80:941E` |
| `$0404` | `$A4` | 2 | X, unsigned 10.6 | `80:9E43` |
| `$0406` | `$A6` | 2 | Y, 10.6 + `$4000` | `80:9E4F` |
| `$0408` | `$A8` | 2 | X velocity, signed 10.6 per frame | `80:9B7F` |
| `$040A` | `$AA` | 2 | Y velocity, signed 10.6 per frame (+ = down) | `80:9830` |
| `$040C` | | 2 | pixel X = `$0404 >> 6` | `80:9E4C` |
| `$040E` | | 2 | pixel Y = `($0406 >> 6) - $100` | `80:9E5C` |
| `$0410`/`$0412` | | 2 | player half-width / half-height against actors, 6 / 10 px. Only writers: `80:90D4` / `80:90DA` (field start). Read by the actor contact test, `\|actor $0C − $040C\| ≤ actor $10 + $0410` and `\|actor $0E + $28 − $040E\| ≤ actor $12 + $0412` (`81:9B4E-9B86`), and at `81:DB33` / `81:DB4D` | `80:90D1-90DA`, `81:9B59`, `81:9B79` |
| `$0420` | | 2 | animation frame (even; index into the sprite tables `80:9F3F`, `80:9FD9`, `80:A073`, `80:A10D`, `80:A1A7`, `80:A241`, `80:A2DB`). Also written as `$20,X` with X = `$90` = `$0400` (common tail step 10) | `80:A616-A6B7`, `80:9DE7`, `80:9DFE` |
| `$0424` | | 2 | walk animation phase, `+= $82` per frame, wraps at `$0C00` | `80:9B23` |
| `$0426` | | 2 | crouch / landing counter | `80:98E9`, `80:98CF` |
| `$0428` | | 2 | air speed limit, `$20..$60` (from ground speed) | `80:9ACD`, `80:9888` |
| `$042A` | | 2 | accumulated upward line pull while crouched | `80:9C30` |
| `$042C`/`$042E` | | 2 | this frame's line pull (X, Y), signed 10.6 | `80:A43E` |
| `$0430` | | 2 | copy of Y velocity at entry | `80:97A4` |
| `$0432` | | 2 | lure-rod frame index (sprite) | `80:A603` |
| `$0434` | | 2 | knockback: low byte = frames, high byte = kind | `80:9752-9788` |
| `$0436` | | 2 | ledge-climb progress `0..$27`, then an 8-frame cooldown (the ladder never touches it) | `80:9601-9613`, `80:969E`, `80:97BE-97C3`, `80:9DB6` |
| `$0438` | | 2 | invulnerability frames, `DEC` per frame | `80:978A` |
| `$043A` | | 2 | exit-door sequence (low byte counts, high byte = exit index `$043B`) | `80:A82B`, `80:A84B` |
| `$043C` | | 2 | death sequence timer (high byte picks the path) | `80:AA00` |
| `$043E` | | 1 | death sub-state (no exit-door code touches it; the crushed path stores it as a word, clearing `$043F`) | `80:AA3B`, `80:AC53` |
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
| 8-10 | **kind** (0-7) of the floor (`81:8B82` result bits 8-10: the largest kind among the floor cells touching the body, §4 "Move with collision") | `80:9908`, `81:8E1B-8E77` |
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
   ladder (`80:9288`) or, for a door, `80:A7EA` (pseudo-code under
   "Ladder" below).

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
4. `JSL 81:8B82` (move with collision, section 4). Result bit 0 (blocked
   by a wall with no snap within 2 px; `A4`/`A6` not written, `81:903C`)
   → `80:917E` (crushed).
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
   otherwise `vx = 0` and the **ledge grab** test runs (`80:9CC4-9DBB`,
   pseudo-code in "Ledge climb → Grab" below).
10. Knockback frame (`80:9DBD-9DFE`; X = `$90` = `$0400`, so `$34,X` is
    `$0434` and `$20,X` is the animation frame `$0420`): if `$0434 ≠ 0`:
    high byte ≠ 0 → `$0420 = 80:9DEB[(($0434 >> 3) & $FF) mod 6]` (bytes
    `42 44 48 42 46 48`; hardware divide `$4204` ÷ `$4206 = 6`, remainder `$4216`,
    `80:9DC8-9DE7`); high byte 0 → `$0420 = $40` when `vy ≥ 0`, `$3E` when
    `vy < 0` (carry of `(vy ^ $8000) << 1` added to `$1F`, doubled,
    `80:9DF1-9DFE`). `$0434 = 0` leaves `$0420` alone.
11. `A6 ≥ $F800` → `80:9170` (fell out of the field).
12. Floor bit and kind flag bit 7 (`$0470[k]`) → `JSL 80:914E` (hazard).
    Both are read from **`$0400`** (`80:9E0A`, `AD 00 04`), the flags the
    previous frame stored, not from `$A0`; kind 0 is never tested
    (`AND #$0700`, `BEQ`, `80:9E12-9E15`).
13. `JSL 81:D3A8`: splash when crossing the water line `$0BBC/$0BBE`
    (sound `$0B`, actor 7 spawned through `81:CC76`, cooldown `$0BC8 = 10`).
14. Write back, derive `$040C/$040E`.

### Ladder, ledge climb and deaths: conventions

Words are 16-bit and wrap mod `$10000`; `s(v)` is `v` read as signed; `>>`
is a logical shift; "byte" marks an 8-bit operation (`SEP #$20`). `X`/`Y`
are the 65816 registers where a routine passes values in them. `$80-$86`
are direct-page scratch cells with a meaning per routine (named in each
block). Calls to `81:8800`, `81:8858`, `81:88CF`, `81:8924`, `81:89C0`,
`81:8B82` follow §4 "Pixel queries" and "Move with collision".

The ladder and ledge-climb paths jump to **`80:9E00`**, so they skip
gravity, air and floor movement, the line pull `80:A37C`, the velocity
clamps, the tail's `81:8B82`, the ledge grab and the knockback frame
(`80:9830-9DFE`). `80:9E00-9E43` still runs: `A6 ≥ $F800` → `80:9170`; the
hazard test on `$0400` (`80:9E0A`); `81:D3A8`; write-back of `$A0-$AA`;
pixel position.

### Ladder (`80:97C6-982E`, `80:94C7-951E`, `80:9276-9484`)

#### Entry test (`80:97C6-982E`, dispatch step 6)

Runs every frame that reaches `80:97C6` (not on a ladder, not climbing,
`$0436` already decremented). Scratch: `$80` row offset, `$82` (byte)
marker − 1, `$84` cell index.

    p = $F8 & $0C00                                  ; 80:97C6-97CB
    if p = 0: goto 80:9830                           ; no Up/Down
    if ($0608 & $E000) >= $A000: goto 80:9830        ; 80:97CE-97D7 unsigned: lure flying or hooked
    if $0614 != 0: goto 80:9830                      ; 80:97D9-97DC
    y = $A6 + ($C200 if p = $0400 else $C000)        ; 80:97DE-97EA: unbiased Y; Down alone probes 8 px lower
    if y >= $8000: goto 80:9830                      ; 80:97EC (BMI)
    $80 = (y & $7E00) >> 3                           ; 80:97EE-97F4: row · 64
    if $A4 >= $8000: goto 80:9830                    ; 80:97F6-97F8 (BMI)
    i = $80 | (($A4 >> 9) & $3F)                     ; 80:97FA-9802
    c = byte $7E:4100[i] − 1                         ; 80:9803-9809 (byte)
    if c >= 2 (unsigned byte):                       ; 80:980A-980C
        i = i − 1                                    ; 80:980E (16-bit DEX: column 0 → previous row's column 63)
        c = byte $7E:4100[i] − 1                     ; 80:980F-9813
        if c >= 2: goto 80:982E                      ; 80:9814-9816
    byte $82 = c    ; 0 = ladder (cell 1), 1 = door (cell 2); $83 untouched   ; 80:9818
    $84 = i                                          ; 80:981A
    if c = 1:                                        ; 80:981C-981D (DEC, BNE)
        if ($F9 & $08) = 0: goto 80:982E             ; 80:981F-9823: door needs Up
        if ($A0 & 2) = 0:  goto 80:982E              ; 80:9825-9829: and the floor bit
    goto SNAP (80:94C7) with Y = $A4, M = 8 bits     ; 80:982B (Y from 80:97FA)
    80:982E: REP #$20, continue at 80:9830 (gravity)

#### Snap (`80:94C7-951E`)

Scratch: `$86` target X, `$80` distance at the previous position.

    byte $FF |= $80        ; = $FE bit 15, cleared each frame at 80:9792   ; 80:94C7-94C9
    t = (($84 & $3F) << 9) + $0200 → $86             ; 80:94CB-94D8: right edge of the marker's column
    $80 = $A4 − $A8 − t                              ; 80:94DA-94E1 ($A8 = vx as loaded)
    f = $A0                                          ; 80:94E3-94E5 (kept in X)
    if $A0 & 2 (on floor):                           ; 80:94E6-94E9
        if s($A4 − t) >= 0: f |= 1;  $A8 = $FFC0     ; 80:94EB-94F9: face left, walk 1 px/frame
        else:               f &= ~1; $A8 = $0040     ; 80:94FB-9503
    e = $A4 + $A8 − t + $40                          ; 80:9505-950D
    if e < $00C1 (unsigned): goto MOUNT              ; 80:9510-9513
    if ((e ^ $80) & $8000) != 0: goto MOUNT          ; 80:9515-9517: e and $80 differ in sign
    $A0 = f                                          ; 80:951C
    goto 80:982E                                     ; 80:951E: normal movement this frame

- Accept: `−$40 ≤ s($A4 + vx − t) ≤ $80`, or the sign rule. On the floor
  (vx forced to ±`$40` toward `t`) that is `−$80 ≤ s($A4 − t) ≤ $C0`.
- Reject: the facing change is stored, `$A8` stays ±`$40` as input to the
  floor movement, and `$FE` bit 15 makes floor step 7 skip walking
  (`80:99FD-9A01`) and the jump keep `vx = 0` without Left/Right
  (`80:9B5C-9B67`). On accept `$A0`'s facing is **not** changed.

#### Mount (`80:9276-92C1`)

    $A4 = $86; $A8 = 0; $AA = 0                      ; 80:9276-927C
    if ($82 & $FF) != 0: goto 80:A7EA (door, see "Exit door")   ; 80:927E-9285
    $A0 = ($A0 & $F029) | $0800                      ; 80:9288-9290: clears bits 1, 2, 4, 6-10; sets 11
    $A6 &= ~$003F                                    ; 80:9292-9295
    x = $84                                          ; 80:9297
    loop:                                            ; 80:9299-92B0
        x = x − $40
        if s(x) < 0: break
        c = byte $7E:4100[x]
        if (c & $F8) != 0 or c = 1: continue         ; solid or ladder: go on up
        break
    $A0 = ($A0 & ~$0020) | ((x & $40) >> 1)          ; 80:92B2-92C0: bit 5 = parity of the first row
                                                     ;   above that is neither solid nor ladder
    fall through to EACH FRAME                       ; 80:92C2, same frame

#### Each frame (`80:92C2-936B`)

Reached from the dispatch (`$A0` bit 11: `80:97AE-97B3` → `80:9729`) and
from the mount. Scratch: `$80` probe offset.

    if $0434 != 0: goto LEAVE                        ; 80:92C2-92C7 (pad copies are 0 then, 80:9761)
    $A8 = 0                                          ; 80:92CA
    u = $F8                                          ; 80:92CC-92CE
    d = $F8 & $0F00
    if d = $0100 or d = $0200:                       ; 80:92CF-92DA: Right alone or Left alone
        if ($A0 & $10) = 0: goto LEAVE               ; 80:92DC-92E3
        u = $0800                                    ; 80:92E6: at the top pose it acts as Up
    if u & $0400:   step = $0040; $80 = $C180        ; 80:92E9-92FA: Down (wins over Up)
    elif u & $0800: step = $FFC0; $80 = $BFC0        ; 80:92FC-9306: Up
    else: goto FRAME                                 ; 80:9309-930A
    n = $A6 + step                                   ; 80:930C-930D: 1 px per frame
    if $0608 & $8000 (line out):                     ; 80:930F-9312
        py = (n >> 6) − $0100                        ; 80:9314-931F
        px = (($A4 >> 6) & $01FE) − ($A0 & 1)        ; 80:9320-932E: the line's hand point
        if 81:8800(px, py) & $FF != 0: n = $A6       ; 80:932F-933B: hand inside a wall: no step
    $A6 = n                                          ; 80:933C
    q = n + $80                                      ; 80:933E-933F: unbiased; Down 6 px below, Up 1 px above
    if q >= $8000: goto LEAVE                        ; 80:9341-9346 (unsigned)
    i = ((q & $7E00) >> 3) | ((($A4 − $0100) >> 9) & $3F)   ; 80:9349-935E: column 4 px left of $A4
    if byte $7E:4100[i] != 1: goto LEAVE             ; 80:935F-936B
    (FRAME)

#### Frame (`80:936E-93F7`)

    k = ((($A0 & $20) << 4) ^ $A6) & $03C0           ; 80:936E-9379
    $0420 = word 80:9487[k >> 5]                     ; 80:937C-9384: index i = ((A6 >> 6) ^ 8·parity) & 15
    t = $A6 + $C380                                  ; 80:9387-938A: unbiased, 14 px below
    if t >= $8000: goto NOTOP                        ; 80:938D-9390
    x = ((t & $7E00) >> 3) | (($A4 >> 9) & $3F)      ; 80:9392-93A2
    repeat 2:                                        ; 80:93A3-93C1
        w = word $7E:40FF[x]     ; low = cell x−1, high = cell x
        if (w & $F8F8) != 0:
            if (word $7E:40BF[x] & $F8F8) = 0: goto FOUND   ; both cells one row up empty
        x = x − $40
    goto NOTOP                                       ; 80:93C1
    FOUND:
        a = ((x & $0FC0) << 3) + $4000 − $A6         ; 80:93C3-93CF: that row's top minus Y
        if s(a) < 0 or a >= $0400: goto NOTOP        ; 80:93D1-93D6
        $0420 = word 80:94A7[(a >> 5) & $1E]         ; 80:93D8-93E3: whole pixels 0-15
        $A0 |= $0010; goto 80:9E00                   ; 80:93E6-93ED
    NOTOP: $A0 &= ~$0010; goto 80:9E00               ; 80:93F0-93F7

`x` is not range-checked: below row 0 the long-indexed reads (`LDA
$7E40FF,X`) go into the edge rows `$7E:4000-40FF`, and a negative `x`
carries into bank `$7F`.

| Table | Size | Index | Values |
|-------|------|-------|--------|
| `80:9487` | 16 words | `i` = climbing phase | `$14 $14 $14 $12 $12 $12 $10 $10 $1A $1A $1A $18 $18 $16 $16 $16` |
| `80:94A7` | 16 words | pixels from Y down to the floor at the top | `$1C $1C $1C $1E $1E $1E $20 $20 $20 $22 $22 $22 $24 $24 $24 $24` |

#### Leaving (`80:93FA-9484`)

    if 81:89C0() != 0: goto FRAME                    ; 80:93FA-9400: body in a wall: stay on
    push $A4, $A6, $AA                               ; 80:9403-940B
    $AA = $0040                                      ; 80:940C-940F
    r = 81:8B82()    ; vx = $A8: 0, or $0408 as loaded when $0434 != 0   ; 80:9411
    pull → $AA, $A6, $A4; $A2 = 0                    ; 80:9415-941E: only the flags r are kept
    if r & 1: goto FRAME                             ; 80:9420-9425
    if r & $8000:                                    ; 80:9428-942B: floor 1 px below
        $A0 = ($A0 & ~$0800) | 2; goto STEPOFF       ; 80:944A-9452
    if $F8 & $0800: $A6 = $0406; goto FRAME          ; 80:942D-9439: Up holds at the top (Y of frame start)
    $A0 &= $F7FD                                     ; 80:943C-9441: off the ladder, in the air
    if $0434 != 0: goto TAIL                         ; 80:9443-9446: keep $A8/$AA as loaded
    STEPOFF:                                         ; 80:9454-9479
        byte $043F = 0
        h = $F9 & 3                                  ; bit 0 Right, bit 1 Left
        h = 0:     $A8 = 0
        h = 1:     $A0 &= ~1; $A8 = $0040
        h = 2, 3:  $A0 |= 1;  $A8 = $FFC0
        $AA = 0
    TAIL: $0426 = 6; $042A = 0; goto 80:9E00         ; 80:947B-9484

There is no jump from a ladder: B is not read on this path. Leaving gives
`vx = ±$40` (or 0) and `vy = 0`; gravity starts on the next frame.

### Ledge climb (`80:9CC4-9DBB`, `80:9521-96A7`, `80:96FA`)

`$0436` is the climb's progress (`0..$27`, 8 per block) and afterwards an
8-frame cooldown (`80:969E`, decremented at `80:97BE-97C3`, tested by the
grab at `80:9CD0`). No ladder code reads or writes it.

#### Grab (`80:9CC4-9DBB`, tail step 9)

Reached from the tail when `r` (`81:8B82` result, in Y) has bit 12 or 13
and not both knockback bytes are non-zero (`80:9C97-9CAB`). Scratch: `$80`
probe X, `$82` upper probe Y, `$84` lower probe Y, `$86` side (1 = wall
right). `81:89C0` overwrites `$80-$86` (`81:89E8-8A21`), hence the stack
copies.

    $A8 = 0                                          ; 80:9CC5
    if s($AA) < 0 or $0614 != 0 or $0436 != 0 or (r & $8000): goto 80:9DBD   ; 80:9CC7-9CD8
    p = ((r >> 4) | $0C00) & $F8     ; r bit 13 (wall left) → $0200, bit 12 → $0100   ; 80:9CDA-9CE1
    if p & $0400: goto 80:9DBD                       ; 80:9CE3-9CE6: Down held
    if (p & $0300) = 0: goto 80:9DBD                 ; 80:9CE8-9CEB: not pushing into the wall
    if p & $0100: side = 1; x = $A4 + $0181          ; 80:9CED-9D03 ($0342 − $01C1)
    else:         side = 0; x = $A4 − $01C1
    $86 = side; $80 = x; $82 = $A6 − $0200           ; 80:9D04-9D0D
    if 81:88CF(x, $82) & $FF != 0: goto 80:9DBD      ; 80:9D0F-9D16: 8 px up must be free
    $84 = $A6                                        ; 80:9D18-9D1F
    if 81:88CF(x, $84) & $FF = 0: goto 80:9DBD       ; 80:9D21-9D2C: at Y it must be solid
    c = X from that call (cell byte); y = $84        ; 80:9D2F, 80:9D3B
    w = word 81:99C8[c & $F8]                        ; 80:9D2F-9D37: low byte = shape row 0
    near = side ? (w & $80) : (w & $01)              ; 80:9D34-9D41: row 0, column 0 or column 7
    if near != 0:                                    ; 80:9D44-9D4E
        c = X from 81:88CF($80, $82); y = $82        ; use the cell above
    k = (side ? 0 : $40) + ((c >> 2) & $3E)          ; 80:9D50-9D60 (byte ROR/LSR, then AND #$7E)
    yNew = (y & $FE00) + word 80:9E60[k]             ; 80:9D61-9D66
    yOld = $A6; $A6 = yNew                           ; 80:9D69-9D6B
    if 81:89C0() != 0: $A6 = yOld; goto 80:9DBD      ; 80:9D6D-9D7A, 80:9DBB
    $A6 = yNew + $FB00; $A4 = $A4 + (side ? $40 : −$40)   ; 80:9D7C-9D98: 20 px up, 1 px in
    o = 81:89C0()                                    ; 80:9D9A
    $A6 = yNew; $A4 = its value before                ; 80:9D9E-9DA2
    if o != 0: $A6 = yOld; goto 80:9DBD              ; 80:9DA6-9DA9, 80:9DBB
    $A0 = ($A0 | $1001) ^ side                       ; 80:9DAB-9DB4: climbing; facing the wall
    $0436 = 0                                        ; 80:9DB6
    goto 80:9DBD (knockback frame, then 80:9E00)     ; 80:9DB9

`81:88CF` returns X = the cell byte (`81:890D`, `81:891E`).

`80:9E60`, 64 words: `k = 2·shape` for a wall on the right (`80:9E60`),
`$40 + 2·shape` on the left (`80:9EA0`); offsets from the cell's top, 10.6.

| Shape | 0 | 1 | 2 | 3 | 4 | 5 | 6 | 7 | 8-15 | 16 | 17 | 18 | 19 | 20-31 |
|-------|---|---|---|---|---|---|---|---|------|----|----|----|----|-------|
| right `80:9E60` | `$0380` | `$0340` | `$0300` | `$02C0` | `$0280` | `$0240` | `$0200` | `$01C0` | 0 | `$0340` | `$0240` | 0 | `$0280` | 0 |
| left `80:9EA0` | `$0380` | `$0340` | `$0300` | `$02C0` | `$0280` | `$0240` | `$0200` | `$01C0` | 0 | `$0280` | 0 | `$0240` | `$0340` | 0 |

#### Climb, each frame (`80:9521-96A7`)

Reached from the dispatch (`$A0` bit 12: `80:97B6-97BB` → `80:972C`) with
X = `$0400` (`80:9733`). Scratch: `$80` probe X (later: facing sign, old
`$0436`), `$82` probe Y, `$84` counter, `$86` probe Y at the start.

    if $0434 != 0: goto END_KEEP                     ; 80:9521-9527 (LDA $34,X with X = $0400)
    $A0 &= ~2                                        ; 80:952A-952D
    j = ($0436 & $FFF8) | (($A0 & 1) ? 0 : 4)        ; 80:952F-953D
    px = ($A4 >> 6) + word 80:96D2[j]                ; 80:953E-954A
    py = (($A6 − $4000) >> 6) + word 80:96D4[j]      ; 80:954B-955B
    $80 = px; $82 = py; $86 = py; $84 = 3            ; 80:955C-9565
    ; 1. the probe pixel must be free; a solid one is followed by its kind's vertical motion
    repeat 3:                                        ; 80:9567-9582
        if 81:8858(px, $82) = 0: goto FIND
        $82 = $82 + word $0440[2 · (X & 7)]          ; X = map word from 81:8858 (81:888F, 81:88A0)
    goto END                                         ; 80:9582
    ; 2. the ledge surface: first solid pixel 1-3 below
    FIND: $84 = 3                                    ; 80:9585-9588
    loop:                                            ; 80:958A-959B
        if 81:8858(px, $82 + 1) != 0: goto HIT
        $82 = $82 + 1
        if --$84 = 0: goto END
    HIT:
        $A0 = ($A0 & $F8FF) | ((X & 7) << 8)          ; 80:959E-95AC: that cell's kind
        d = $82 − $86                                ; 80:95AE-95B3
        if d != 0:                                   ; follow the surface
            $A8 = 0; $AA = d << 6                    ; 80:95B5-95BD
            MOVE: crushed → 80:917E; blocked → BLOCKED   ; 80:95BF-95C9
    ; 3. input
    $A8 = 0; $AA = 0                                 ; 80:95CC-95CE
    g = ($A0 & 1) ? $0001 : $FFFF   (in $80)         ; 80:95D0-95D7: Left is forward when facing left
    s = 0                                            ; 80:95D9-9600, later tests override:
    if $F8 & $0800: s = 1                            ;   Up
    if $F8 & $0400: s = $FFFF                        ;   Down
    if $F8 & $0200: s = g                            ;   Left
    if $F8 & $0100: s = −g                           ;   Right
    old = $0436 → $80                                ; 80:9601-9604
    if old & 2: s = s << 1                           ; 80:9606-960D
    $0436 = old + s                                  ; 80:960E-9613
    if ((old ^ $0436) & $FFF8) != 0:                 ; 80:9616-961B: entered another block
        if s($0436) < 0 or $0436 >= $28: goto END    ; 80:961D-9625 (signed, then unsigned)
        j = ($0436 & $FFF8) | (s(s) < 0 ? 4 : 0)     ; 80:9627-9632
        $A8 = word 80:96AA[j], negated if $A0 bit 0  ; 80:9633-963F
        $AA = word 80:96AC[j]                        ; 80:9641-9644
    MOVE: crushed → 80:917E; blocked → BLOCKED       ; 80:9646-964E
    $A8 = 0; $AA = 0                                 ; 80:9650-9652
    $0420 = (($0436 & $FFF8) >> 2) + $0034           ; 80:9654-9660 (ADC #$0034): $34-$3C
    goto 80:9E00                                     ; 80:9663
    BLOCKED:                                         ; 80:9666-9677
        $A4 = X; $A6 = Y      ; position before MOVE, returned by 80:96FA
        $A8 = 0; $AA = 0
        if 81:8B82() & 1: goto 80:917E
    END: $A8 = 0; $AA = 0                            ; 80:967A-967C
    END_KEEP:                                        ; 80:967E-96A7
        $A0 &= $E8F9          ; clears bits 1, 2, 8-10, 12
        byte $043F = 0
        if s($0436) >= 0 and $0436 >= $28: $A0 |= 2   ; climbed up: on the floor
        $0436 = 8; $0426 = 8
        goto 80:9E00

With `s = ±1` the counter runs 0, 1, 2, 4, 5, 6, 8, …: four units per three
frames, so a full climb takes 30 frames. Down (or the side away from the
wall) runs `$0436` back, undoing the steps; below 0 the player lets go
(END without the floor bit).

#### Mover (`80:96FA-9728`, JSR)

    x0 = $A4; y0 = $A6                               ; 80:96FA-96FF (pushed)
    r = 81:8B82()                                    ; 80:9700 (writes $A2/$A4/$A6, not $A8/$AA)
    X = x0; Y = y0                                   ; 80:9704-9705
    if r & 1: return A = $FFFF          (N set: crushed)            ; 80:9706-9709, 80:9725-9728
    if x0 + $A8 != $A4 or y0 + $AA != $A6:
        return A = 0, carry set         (blocked)                   ; 80:970B-9719, 80:9720-9724
    return A = 0, carry clear                                       ; 80:971B-971F

The callers test N (`BPL`) first, then carry.

#### Tables

`80:96AA`, 40 bytes: the step applied on entering a block, `j = 8·block`
going forward, `8·block + 4` going back (words: vx, vy; vx negated facing
left).

| Block (`$0436`) | Forward vx, vy (`80:96AA+8b`) | Back vx, vy (`80:96AE+8b`) |
|-----------------|-------------------------------|----------------------------|
| 0 (`0-7`) | `$0000, $0000` (not reached) | `$0000, $0100` |
| 1 (`8-$F`) | `$0000, $FF00` | `$FE00, $0400` |
| 2 (`$10-$17`) | `$0200, $FC00` | `$0000, $0000` |
| 3 (`$18-$1F`) | `$0000, $0000` | `$0000, $0000` |
| 4 (`$20-$27`) | `$0000, $0000` | `$0000, $0000` (not reached) |

The climb is 4 px up, then 16 px up and 8 px toward the wall; going back
undoes it.

`80:96D2`, 40 bytes: probe offsets in pixels (words, signed), `j = 8·block`
facing left, `+4` facing right. They keep the probe on the same field pixel
while the player moves.

| Block | Facing left (x, y) `80:96D2+8b` | Facing right (x, y) `80:96D6+8b` |
|-------|-------------------------------|--------------------------------|
| 0 | −8, −7 | +7, −7 |
| 1 | −8, −3 | +7, −3 |
| 2, 3, 4 | 0, +13 | −1, +13 |

### Deaths (`80:91AB`, `80:914E`, `80:9170`, `80:917E`, `80:AA00-ACAD`)

#### Start (`80:91AB-91D3`, JSR)

    if ($043A | $043C) != 0: return carry set        ; 80:91AB-91B3, 80:91D2
    $0608 |= $0080          ; line disabled          ; 80:91B5-91BB
    $0202 |= $0400                                   ; 80:91BE-91C4
    $0434 = 0; $043C = $003C                         ; 80:91C7-91CD
    return carry clear                               ; 80:91D0

| Entry | Reached from | When start succeeds | Then |
|-------|--------------|---------------------|------|
| `80:914E` (JSL) | `80:9E21` floor kind flag bit 7 (tested on `$0400`); `80:E9FB` time out (`$026E` BCD time wrapped below 0, `80:E9D9-E9F8`) | sound 5 (`JSL 80:8968`); `$043C = $003C`; `$0420 = $0092`; byte `$043E = $80` (`80:9153-916D`) | `RTL` (`80:916F`): from `80:9E21` the frame goes on at `80:9E25` and this frame's `$A0-$AA` are written back |
| `80:9170` (JMP) | `80:9E07` (`A6 ≥ $F800`) | `$043C = $0003` (`80:9175-9178`) | `JMP 80:972F` (`80:917B`) |
| `80:917E` (JMP) | `80:9BBC` tail, `80:95C4`, `80:964B`, `80:9677` climb (`81:8B82` bit 0) | sound 6; `$043C = $013C`; `$0400 = $A0`, `$0404 = $A4`, `$0406 = $A6` only; byte `$043E = $20` (`$043F` untouched) (`80:9183-91A6`) | `JMP 80:972F` (`80:91A8`) |

`80:9170` and `80:917E` are entered with only the return address to
`80:87A2` on the stack and re-run the player update, which goes to `80:AA00`
at `80:9740-9745`: the death step runs in the same frame. After `80:9170`
the frame's movement is lost (nothing was written back), so the first fall
step starts from `$0400-$040A` as the previous frame left them. The death
code never clears `$0400` bits 11/12.

#### Dispatch (`80:AA00-AA25`)

Entered with A = `$043C` (`80:9740`); `h = $043D` (`XBA`, `AND #$FF`).

| `h` | Path |
|-----|------|
| 0, 3, 4 | FALL `80:AB26` |
| 1 | CRUSH `80:AC0A` |
| `$FF` | HOP `80:AA32` |
| 2, 5-`$FE` | END `80:AA28` |

A byte search of the whole ROM for absolute and long stores, `INC`/`DEC`
and `TSB`/`TRB` on `$043C`/`$043D` finds only `80:9101` (0), `80:915D`,
`80:9178`, `80:918D`, `80:91CD`, `80:AAF2` and the byte `DEC`s `80:AA34`,
`80:AB28`, `80:AC0C`, so `h` is 0, 1 or `$FF`; the `h` = 2-4 branches have
no writer (indexed `$3C,X` stores were checked in the listing only).

#### Fall (`80:AB26-ABF9`)

Scratch: `$80` table pointer.

    byte $043C −= 1; if 0: goto SPAWN                ; 80:AB26-AB2F
    $A0..$AA = $0400..$040A                          ; 80:AB32-AB4E
    if $A0 & 2: $A8 = 0                              ; 80:AB50-AB57
    v = $AA + $8012; if v >= $8180: v = $8180        ; 80:AB59-AB64 (biased: gravity $12, cap $180)
    $AA = v ^ $8000                                  ; 80:AB67-AB6A
    r = 81:8B82()                                    ; 80:AB6C-AB70
    if (r & 1) = 0:                                  ; 80:AB71-AB74
        $A0 &= ~2                                    ; 80:AB76-AB79
        if r & $8000: $A0 |= 2; $AA = $0040          ; 80:AB7B-AB88
        if r & $4000: $AA = 0                        ; 80:AB8A-AB90
        if r & $3000: $A8 = 0                        ; 80:AB92-AB97
        if $A6 >= $F800: $A6 = $F800                 ; 80:AB99-ABA3 (unsigned)
        JSL 81:D3A8                                  ; 80:ABA5 (splash)
        $0400..$040A = $A0..$AA                      ; 80:ABA9-ABC4
    JSR 80:AB07                                      ; 80:ABC7
    $80 = ($A0 & 2) ? $ABFA : $AC02                  ; 80:ABCA-ABD7
    y = ($0420 − $0092) & $00FE                      ; 80:ABD9-ABE3
    a = byte $043E − byte 80:[$80 + y]               ; 80:ABE4-ABEA (byte SBC ($80),Y; DB = $80)
    if borrow: byte $0420 += 2 (two byte INCs); a = $80   ; 80:ABEC-ABF4
    byte $043E = a                                   ; 80:ABF6
    RTS                                              ; 80:ABF9, M still 8-bit

| Table | Bytes at `y` = 0, 2, 4, 6 (odd bytes 0) |
|-------|------------------------------------------|
| `80:ABFA` (on floor) | `$10 $18 $18 $00` |
| `80:AC02` (in the air) | `$10 $06 $00 $00` |

From `80:914E` (`$0420 = $92`, `$043E = $80`): the frame advances on the
step whose subtraction borrows, i.e. every 9th step at `$10`, every 6th at
`$18`, every 22nd at `$06`, never at `$00`. On the floor: `$92` → `$94` →
`$96` → `$98`, which stays; in the air: `$92` → `$94` → `$96`, which waits
for the floor table.

**After `80:9170`** the first step runs in the frame that reached
`80:9E07`, with `$043E` = 0 (`STZ $043E` at field set-up, `80:9104`; only
the death paths write it, and each death ends the field) and `$0420` as
this frame's player update left it. `80:9E07` lies in the common tail, which
the ladder and ledge-climb paths also reach (`80:9E00`), but a fall out of
the field is in the air, where every frame runs the air control
(`80:984D-98E3`, no branch around `80:98DB-98E3`): `$0420 = $2C + 2·⌊$0426'/4⌋`
with `$0426' = min($0426 + 1, $F)`, so `$2C`, `$2E`, `$30` or `$32`; step 10
of the tail then replaces it while `$0434 ≠ 0` with `$3E`/`$40` (high byte 0)
or `80:9DEB[...]` = `$42`, `$44`, `$46`, `$48`. The ladder and ledge frames
(`80:9384`, `80:93E3`, `80:9660`) would need their cell tests to pass with
the body below row 63, which this list does not cover. So `y = ($0420 −
$92) & $FE` is one of `$9A`, `$9C`, `$9E`, `$A0`, `$AC-$B6`, and the first
step reads `80:AC9C-ACB8` (in the air) or `80:AC94-ACB0` (on a floor:
`81:8B82` can find one in the border rows below the map, §4 quirk 6): bytes
of the crushed path `80:AC84-ACAD` and of `80:ACAE`. All ten are non-zero,
so with `$043E = 0` the step borrows: `$0420 += 2`, `$043E = $80`. The
second step (next frame) reads two bytes on (`80:AC9E-ACBA` / `80:AC96-ACB2`)
unless the player sprite of the first frame rewrote `$0420`: `80:A5E5-A600`
stores `$4A + $0616` (rod angle, so `$4A-$68`) when the floor bit is clear,
`$0426 ≥ $F` and the line is hooked (`$0608 & $C000 = $C000`; the death
start only adds bit 7, `80:91B5`), which moves the second read to
`80:ACBA-ACD8` / `80:ACB2-ACD0`. Both steps only change the frame drawn
(`$0420`, two frames) and `$043E`, which SPAWN sets to 3 in the frame after
(`80:AB02`). A bit-exact port must read those ROM bytes
(`tools/physcheck/fall_table_reads.py` prints each read and its outcome).

#### Crushed (`80:AC0A-AC81`)

Scratch: `$80` free rows, `$82-$86` see SCAN.

    byte $043C −= 1; if 0: goto SPAWN                ; 80:AC0A-AC13
    $84 = $FFC0; $86 = $20; up = SCAN (pushed)       ; 80:AC16-AC23
    $84 = $0040; $86 = 8;   down = SCAN              ; 80:AC24-AC2E (Y = last probe Y)
    $80 = n = up + down                              ; 80:AC31-AC35 (ADC $01,S)
    $0406 = Y − $0380        ; = $0406 + $40·down − $100   ; 80:AC37-AC3C
    JSR 80:AB07                                      ; 80:AC3F
    a = min(n, $20)                                  ; 80:AC42-AC49
    w = word $043E           ; $043E | $043F << 8   ; 80:AC4C (16-bit CMP)
    if a > w: goto RELEASE                           ; 80:AC4F-AC51
    if a < w: word $043E = a ; clears $043F          ; 80:AC53
    if a < 8: goto RELEASE                           ; 80:AC56-AC59
    JSR 80:ACAE with A = a, Y = $4680                ; 80:AC5B-AC5E (squashed sprite)
    $0420 = $0090; $0226 = 0                         ; 80:AC61-AC67
    RTS                                              ; 80:AC6A
    RELEASE:                                         ; 80:AC6B-AC81
        $0406 += ($20 − a) << 5
        JSR 80:AB07
        goto SPAWN

    SCAN (80:AC84-ACAD):
        x = $0404; y = $0406 + $0280; $82 = 0
        loop:
            if 81:8924(x, y) & $FF != 0: break       ; X, Y saved around the call
            y = y + $84; $82 = $82 + 1
            if $82 >= $86: break                     ; unsigned
        return A = $82, Y = y

`81:8924` overwrites only `$80` (`81:8976`, `81:898B`). On the first crush
frame `$043E = $20` and `$043F` holds the walk-release timer (up to 8), so
`a > w` cannot happen on that frame; a non-zero `$043F` only gets cleared by
the word store, which a port must reproduce.

**`80:ACAE-AE7F`** (graphics): the squashed player, `a` = 8..`$20` pixel
rows tall, drawn into `$7E:6000-617F` (DB = `$7E`, `80:ACB7-ACBC`). Source
and destination are 3 tiles (24 px) wide and 4 tiles (32 px) tall, 4bpp,
one band of 3 tiles = `$60` bytes: the source is the frame at
`$8F:8000 + $4680` (`$92`, `80:ACB0`), bytes `+$00/+$10` (tile 0, planes
0-1/2-3), `+$20/+$30` (tile 1), `+$40/+$50` (tile 2) of each row.

    $80 = a; $82 = a >> 1; s = $1F (source row, $84); Y = $12E   ; 80:ACB2-ACC2
    for each destination row, bottom to top (Y −= 2, −$52 at a band edge, 80:AE6B-AE7A):
      s < 0: the row is cleared                                     ; 80:ACC5-ACC9, 80:AE56-AE68
      else source row s (X = $92 + 2·((s & $18)·6 | s & 7), 80:ACCC-ACE3):
        a ≥ $1D: copied                                             ; 80:AE15-AE3C
        $19 ≤ a < $1D: tile 0 one pixel left (v<<1, rightmost pixel kept),
            tile 2 one pixel right (v>>1, leftmost kept), tile 1 copied   ; 80:ADAD-AE13
        a < $19: tiles 0/2 two pixels out, tile 1 spread one pixel each way
            around its middle (bits 3-4 kept)                       ; 80:ACF6-ADAA
      $82 += $20; while $82 ≥ a: $82 −= a, s −= 1                   ; 80:AE3F-AE54

So the 32 source rows are sampled into the bottom `a` rows (rows `32/a`
apart, starting half a step in), the rows above are cleared, and the figure
is widened by 2 px at heights 25-28 and by 4 px below 25. `STZ $0226`
(`80:AC67`) makes the sprite builder's compare (`80:A619-A624`) request the
upload of the buffer again.

#### Spawn (`80:AAD0-AB04`)

    $82 = 0                                          ; 80:AAD2 (actor parameter)
    if JSL 81:CC72 with A = 0 succeeds (carry clear):   ; 80:AAD4-AADB
        actor at $92: +4 = $0404, +6 = $0406         ; 80:AADD-AAE7
    $0400 &= ~$0702                                  ; 80:AAE9-AAEC: floor and kind bits
    $043C = $FF78; $040A = $FF60; byte $043E = 3     ; 80:AAEF-AB02
    goto HOP (same frame)                            ; 80:AB04

`81:CC72` → `81:CC76`: a free slot among the 12 at `$0800 + $2A·j`
(`81:CCB4-CCCB`), its address in `$92` (`81:CCCD`), type 0 with definition
`$0490[0]` (`81:CCED`), then the type's init (`81:CC7E`).

#### Hop (`80:AA32-AACF`)

No collision; works on `$0400-$040A` directly.

    byte $043C −= 1; if 0: goto END                  ; 80:AA32-AA39
    if $043E & 1:                                    ; 80:AA3B-AA42
        $040A += 8                                   ; 80:AA44-AA48
        if s($040A) >= $30: $043E &= ~3              ; 80:AA4B-AA56 (biased compare with $8030)
    else:
        $040A −= 2                                   ; 80:AA5B-AA5D
        if s($040A) < 0: $043E |= 1; $0400 ^= 1      ; 80:AA60-AA6E (turns round)
    a = (s($040A) < 0 and ($043E & 2) = 0) ? 0 : $040A   ; 80:AA71-AA7E
    a = a + $20; if $0400 & 1: a = −a                ; 80:AA81-AA90
    $0408 = a                                        ; 80:AA91
    $0404 = $0404 + a                    (carry out c)   ; 80:AA94-AA98
    $0406 = $0406 + $040A + c            (no CLC)        ; 80:AA9B-AAA1
    JSR 80:AB07                                      ; 80:AAA4
    if $043E & 1:            f = 0                   ; 80:AAA7-AAAE
    elif s($040A) >= $18:    f = 2; goto store       ; 80:AAB0-AABC
    else:                    f = 4
    if ($0400 & 1) = 0: f ^= 4                       ; 80:AAC1-AACB
    store: $0420 = f; RTS                            ; 80:AACC-AACF

`vy` starts at `$FF60` and grows by 8 per frame until it is at least `$30`
(bits 0-1 of `$043E` set); then it shrinks by 2 per frame until negative,
the player turns round, `vy` grows by 8 again until `≥ $30`, and so on (bit
1 stays clear after the first phase). `vx = ±(vy + $20)` (facing left:
minus), with `vy` taken as 0 while it is negative after the first phase.

#### End and pixel position

`80:AA28-AA31`: `$0202 |= $8000` (the field loop ends), `RTS`.

`80:AB07-AB25`: `$040C = $0404 >> 6`; `$040E = ($0406 − $4000) >> 6`. This
differs from `80:9E43` (`($0406 >> 6) − $100`) when `$0406 < $4000`.

#### Timeline

| Cause | Frames |
|-------|--------|
| `80:914E` | FALL on the next 59 frames (`$043C` low byte `$3B..$01`), SPAWN + first HOP on the 60th |
| `80:9170` | FALL in the same frame and the next (`$02`, `$01`), SPAWN + HOP on the third |
| `80:917E` | CRUSH in the same frame and up to 58 more, SPAWN + HOP on RELEASE or when the low byte reaches 0 |
| SPAWN | 119 HOP steps (`$77..$01`, the first in the SPAWN frame), END on the next frame |

Byte `DEC $043C` changes only the low byte (`80:AA34`, `80:AB28`,
`80:AC0C`).

### Listing notes for `80:91D4-972E`

The listing's `sub_0091D4` (1124 bytes) is several pieces:

| Range | What |
|-------|------|
| `80:91D4-9240` | knockback start (below), `JSL` from `81:DB63`; `RTL` at `80:9238` and `80:9240`. The "overlapping decode" at `80:9206-9223` is the tracer losing the widths at `PLP` (`80:9202`); read with `lin.py --mx 00` |
| `80:9241-9275` | a second knockback start ("gap 53 bytes" in that listing; `sub_009241` in a listing with `tools/um_entries_static.txt`), `JSL` from `81:B290` (below) |
| `80:9276-9484` | ladder blocks of `80:972F` |
| `80:9487-94C6` | tables `80:9487`, `80:94A7` ("gap 64 bytes") |
| `80:94C7-951E` | snap |
| `80:9521-96A7` | ledge climb |
| `80:96AA-96F9` | tables `80:96AA`, `80:96D2` ("gap 80 bytes") |
| `80:96FA-9728` | mover (`JSR`) |
| `80:9729`, `80:972C` | `JMP 80:92C2` / `JMP 80:9521` for the dispatch |

The census in `tools/um_widths.txt` ran `80:9276-96A7` and
`80:96FA-971F` with 16-bit A and X except `80:9456-9459`, `80:9687-968A`
and `80:94C7-94CB` (8-bit A), as the listing decodes them. `80:AA00-AE7F`
and `80:914E-9240` did not run in either census (the 24000-frame
`ref/census-24k/exec_mx.txt` has no address there); their decode was checked by hand
(every `SEP #$20` pairs with a `REP` before the next 16-bit immediate; the
"gap 16 bytes" at `80:ABFA` is the two tables). The FALL path returns from
`80:972F` with 8-bit A (`80:ABE4` … `80:ABF9`); `80:B25B` begins with `REP
#$30`.

### Knockback start (`80:91D4`)

Called (`JSL`) by the `$0A00` objects' contact (`81:DB5C-DB67`) and the
actor contact handlers (`81:9BC2-9BD1`), A bit 0 = direction, Y = speed and
kind:

    if $0438 | $043A | $043C ≠ 0: $0438 = 2; return        80:91D7-91E0, 80:9239-9240
    $0438 = $3C                                            80:91E2-91E5
    $0408 = A bit 0 ? −(Y & $7FFF) : (Y & $7FFF); $040A = $FF00     80:91E8-91FC
    k = $78; if Y bit 15: $0400 bit 0 = A bit 0, k = $178  80:91FF-9219 (PLY sets N)
    if ($0434 & $FF) = 0: $0434 = k, sound request 8       80:921C-922B
    $0608 |= $80   (line disabled)                         80:922F-9235

`$0434` high byte 1 is the "kind" that the entry dispatch turns into
invulnerability and a `$60`-frame plain timer (step 3 above).

### Second knockback start (`80:9241`)

Only caller `81:B290` (every direct call in the full listing, and no
other `JSL $809241` bytes), in `81:B287`, the player-contact handler
(`def+$1C`, entered through `81:9B9B`) of actor types `$15` and `$35`
(definitions `81:D692`, `81:D872`). Type `$15` sits in slots 3/4 of
fields `$07`, `$28`, `$2A` with no spawn cell and group limit 0; it is
made by the type `$13`/`$14` actors of the same fields (`81:B0F4-B0FA`:
`81:CC8A` with the slot `+$1E − $94 + 1`, `$94` = 0 for `81:B021`, 2 for
`81:B030`). `81:B287` stores `+$22 = $78` and calls with A = `$0078`:

    if $0438 | $043A | $043C ≠ 0: $0438 = 2; return        80:9243-924D → 80:9239-9240
    $0438 = $1E                                            80:924F-9252
    $0434 = A | $0100   (= $0178)                          80:9255-9259
    sound request 8                                        80:925C-925F
    $0400 ^= 1          (facing turned round)              80:9263-9269
    $0608 |= $80        (line disabled)                    80:926C-9272

Unlike `80:91D4` it leaves the velocity alone and writes `$0434` even
while a knockback runs. The entry dispatch then zeroes the pad copies and
holds `$0438 = $3C` for `$78` frames, then `$60` more frames as a plain
timer (step 3 above), so the `$1E` stored here is overwritten on the next
player update. Back in `81:B294-B2B1` the actor sets its flag bit 13 (no
more contact) and keeps its offset from the player, `+$24 = +$04 −
$0404`, `+$26 = +$06 − $0406 + $100`.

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
(`81:8800` adds `$20` to Y). The line solver's segment trace does not use
them that way: its cell loaders `80:E29E`/`80:E300` read row −1
(`$7E:40C0`) for every negative row and row 64 (`$7E:5100`) for rows
64..575 (`80:E284-E29C`, `80:E2E6-E2FE`; §5 "Line solver", Cell masks).
Built at field setup by `80:AF87` (decompressor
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
| `81:92E2` | shape (32 entries) | `$00` for 0, `$30` for 1-15 and 20-31, `$90` for 16-17, `$60` for 18-19 (slope class, read at `81:8E8E-8EDF`; §4 "Collision tables") |

Shapes read from `81:99C8`: 1-8 = bottom 1..8 rows solid (8 = full); 9-15 =
top 7..1 rows solid; 16-19 = floor slopes (2:1, e.g. 16 =
`00 00 00 00 03 0F 3F FF`); 20-23 = ceiling slopes.

### Kind tables (per field)

Cleared by `82:8037` (called from field setup `81:ED82`); filled by the
field's gimmick handlers (slots `$0670`, handler table `82:A75B` indexed by
the field record's bytes `$14..$1A`, `81:ED0C-ED4E`; the handlers are in
"Field objects (gimmicks)" below).

| Table | Size | Meaning | Evidence |
|-------|------|---------|----------|
| `$0440[2k]` | word | vertical motion of kind-k cells, px per frame (moving floors) | `80:D3CC`, `80:D71B`, `80:C259` |
| `$0450[2k]` | word | horizontal speed, 10.6 (conveyors) | `80:990F`, `80:913B` |
| `$0460[2k]` | word | whole-pixel step from `$0450` this frame | `82:80FB-812D` |
| `$0470[k]` | byte | flags: bit 0 line cutter, 2 water current, 3 no slope nudge, 5 lure bounces off (not hookable), 6 slippery / also skips `82:80F3`, 7 hazard | `80:C8BB`, `80:992B`, `80:9949`, `80:C08B`, `80:9923`, `80:9E1F` |
| `$0478[k]` | byte | sub-pixel accumulator for `$0460` | `82:8112` |

Ids `$10`/`$11` (phase plates) and `$18`/`$19` (plank bridges) keep
constants in `$0440`: `$0440[2t] = 1` and `$0440[2t+2] = −1` for kinds t
and t+1 every frame (`82:913F-914A`, `82:9337-9342`), and choose motion per
cell through the cells' kind bits (`82:920D-921B`, `82:94BC-951C`).

`82:80F3`, per frame for k = 7..0 with `$0450[2k] ≠ 0` and flag bit 6
clear: `t = ($0450[2k] << 2) + $0478[k]`; `$0478[k] = t & $FF`;
`$0460[2k] = sign-extend(t >> 8)`.

### Field objects (gimmicks)

A field has seven object slots t = 1..7. Slot t's object configures **kind
t** of the cell map: its handlers write `$0440[2t]`, `$0450[2t]`, `$0470[t]`
and draw cells whose kind bits are t. Kind 0 is never configured (slot 0
is empty, `81:ED09`, and every loop starts at t = 1). Everything below is
read from `82:8037-82:A75A`; lines marked **verified** were checked with
the Mesen script named under "Verification" below.

Notation: `ws` = slot t's workspace `$0700 + $20·(t−1)`; `cell[i]` =
`$7E:4100 + i` (i = row·$40 + column); "word cell[i] = $wxyz" writes cell i
= `$yz` and cell i+1 = `$wx`; K = `t | t<<8` (kind t in both bytes,
computed as `(($92 << 8) | $92) >> 1`, e.g. `82:888D-8896`); shapes and
kinds as in "Map" above (`$40` = shape 8 full, `$0303` = two empty cells
with kind bits 3).

#### Slots and structures

- Record bytes `$14-$1A` → object ids `$0662-$066E` (`81:ED0C-ED26`). Id 0
  stores `$0670[2t] = 0` (`81:ED46`): no object, its marker cells are left
  as they are (`80:B068`). Otherwise `$0670[2t]` = word `82:A75B[2·id]`
  (`81:ED4A-ED4E`), a structure in bank `$82`.
- The table has 64 entries (`82:A75B-A7DA`); structures are 15 bytes
  (`82:A7DC`, `82:A7EB`, … `82:AA7F`); `82:A7DB` is a lone RTS used for every
  empty handler.

| Offset | Called by | Meaning |
|--------|-----------|---------|
| `+0` | `82:80DD` | per frame (play loop step 6) |
| `+2` | `82:8080` | init, before the map is decompressed |
| `+4` | `82:80AE` | after cell placement (field set-up) |
| `+6` | `82:8595` | placement, once per marker cell |
| `+8` | `82:8147` | sprites (play loop step 15) |
| `+$0A-$0C` | `81:EE84-EE8E` | 24-bit graphics source (object graphics load in `81:ED87`, a VRAM upload: `81:ED89-ED8B`) |
| `+$0D` | `81:EEC5-EF0C` | graphics parameter (same loader) |
| `+$0E` | `82:8201`, `82:A465` | sprite frame base for the `+8` handlers |

The five bytes at `+$0A` are graphics only; every physics constant is an
immediate in the `+2`/`+4` handlers, which is why ids with the same
behaviour have different init handlers.

Workspace `$0700-$07DF` (`82:8058-8063` clears it): slot t at `$0700 +
$20·(t−1)` (`82:806D-808D`, `82:80CC-80EA`). Words `ws+0..ws+6` are the
object's state; `ws+8..ws+$1F` hold up to six 4-byte entries (`82:8347`,
`82:86D6-86E7`) or six 2-byte entries (`82:8363`).

#### Dispatch

    82:8037 (init; JSL from 81:ED82, field set-up, before 80:AF87):
      $0440-$046F = 0 (words, k = 7..0)                       82:803B-8049
      $0470-$047F = 0 (16-bit STZ, X = 6..0)                  82:804B-8056
      $0700-$07DF = 0; $06FC = $06FE = 0                      82:8058-8068
      for t = 1..7: if $0670[2t] ≠ 0:                         82:806D-8094
          $90 = t, $92 = 2t, $94 = ws;  JSR (+2)
    82:8097 (JSL 80:8734, after 80:AF87 placed the map): same loop, JSR (+4)
                                                              82:8097-80C4
    82:8593 (JSL 80:B06C, for each cell 4..7 whose slot has a structure,
             X = structure, Y = cell index): JSR (+6)         82:8593-8598
             ($90-$94 are not set; the handler finds its slot from the
              cell, 82:815D)
    82:80C5 (per frame; JSL 80:879B):                         82:80C5-80F2
      82:80F3 (conveyor steps, below)
      for t = 1..7: if $0670[2t] ≠ 0: $90 = ws, $92 = 2t;  JSR (+0)
    82:8132 (per frame, sprite phase; JSL 80:87C2): same loop, JSR (+8)
                                                              82:8132-815C

`82:80C5` also runs once in the field banner with the pads and `$0250`
zeroed (`82:C893-C8A2`, before the frame loop; **verified**: objects have
moved once at the first logged frame) and in the loop `80:8635-86D2`
(`80:865E`, docs/disasm.md). Order inside a frame: conveyor steps, then
slots 1..7 in order, all before the player update (`80:972F`), so
`$0440[2t]` is the motion the kind-t cells made **this** frame.

`82:80F3` (k = 7..0; skipped when `$0450[2k] = 0` or `$0470[k]` bit 6):

    s = ($0450[2k] << 2) + $0478[k]          (16-bit; $0478 read as a byte)
    $0478[k] = s & $FF                        (8-bit store, 82:811B-811D)
    $0460[2k] = sign-extend(s >> 8 as a byte) (82:8122-812D)

#### Helpers

| Routine | Does |
|---------|------|
| `82:815D` | X = workspace of the slot whose marker is in cell[Y]: `$0700 + $20·((cell[Y] − 1) & 7)` (hardware multiply `$4202/$4203`, `82:815E-8175`) |
| `82:8177` | row run from Y: cell[Y] and the equal cells right of it in the same row are cleared to 0; A = run length n (`82:817D-81A3`) |
| `82:81A7` | column run from Y: the equal cells below Y are cleared (cell[Y] is not); A = n·`$40`, n counting cell Y (`82:81AB-81D6`) |
| `82:8347` | X = first 4-byte entry at ws+8, +`$C` … +`$1C` whose first word is 0; a 7th hangs (`82:8357`) |
| `82:8363` | same, 2-byte entries ws+8 … ws+`$12` (`82:8363-837C`, reached only from `82:930A`) |
| `82:837D` | Y = `$0680 + $06FC`, `$06FC += A`; hangs if the total reaches `$7D` (`82:8386`) |
| `82:8395` | Y = `$06FE`, `$06FE += A`; hangs above `$0800` (`82:839E`); offsets into `$7E:5800` |
| `82:8584` | hangs if t = 7 or slot t+1 has an object (`82:8586-8590`); used by the objects that claim kind t+1 |
| `82:81DB`, `82:81FA`, `82:83FF`, `82:84C2` | screen position, sprite frame, BG1 tilemap copy + VRAM queue (`80:8AA4`) — graphics |

#### Constant-setting objects (`+2`/`+4` only)

    82:85BA (+2):  $0450[2t] = $0020                              82:85BC-85C1
    82:85C5 (+2):  $0450[2t] = $FFE0                              82:85C7-85CC
    82:85D0 (+2):  $0450[2t] = $0040                              82:85D2-85D7
    82:85DB (+2):  $0450[2t] = $0020; word $0470+t = $0080        82:85DD-85EA
    82:8599 (+2):  word $0470+t = $0080                           82:859B-85A0
    82:85A4 (+2):  word $0470+t = $0060                           82:85A6-85AB
    82:85AF (+2):  word $0470+t = $00A0                           82:85B1-85B6
    82:9E57 (+4):  word $0470+t = $004C                           82:9E59-9E5E

The flag stores are 16-bit (REP #$30), so they also write `$0470[t+1] = 0`
(t = 7: `$0478`, kind 0's accumulator). Inits run in slot order, so a
later slot's init rewrites its own byte; `82:9E57` runs in the `+4` pass
after every init. In the two fields that use it (`$04` slot 7, `$06` slot
2, slot 3 empty) nothing is lost.

`82:85EE` (`+0` of `82:A7DC` only): `ws+0 += $0450[2t]`; when bits 6-15
change, colours `$7E:52E2-52E8` rotate one step (direction by sign) and 6
colours from `$71` are queued — graphics (docs/gfx.md "Palette cycling",
`82:85F0-8666`). Ids `$05-$07` have no `+0`, so they do not cycle.

#### Lift shafts (`82:866A` family)

Map layout (fields `$06`, `$16`, read with the cell maps): a 4-cell-wide
shaft, columns c..c+3; column c holds the marker t from row r0 to r1 (n
cells); the other cells are actor pairs `03 07`, which `80:B107-B155`
turns into `03 03` before the scan reaches them.

    +6  82:866A (Y = top marker cell):
      ws = 82:815D(Y); e = 82:8347                           82:866C-8670
      e.+0 = Y − $40                    (row r0−1, column c)  82:8673-8678
      m = cell[Y]                                             82:867B-8684
      e.+2 = 82:81A7(Y) + $80           ((n+2)·$40)           82:8685-868C
      for j = 0 .. n+1:                                       82:868E-86AA
          if cell[e.+0 + $40j + 1] == m:  (byte compare)      82:8698-86A1
              word cell[e.+0 + $40j] = 0                       82:86AF-86B2
              ws+6 = (8·(n+2−j)) mod ws+2                      82:86B8-86C4
              stop
    +2  ws+0 = speed (8.8 px/frame), ws+2 = period P (px):
        82:870A  $80, $60      82:8719  $80, $180     82:8728  $80, $80
        82:8737  $80, $80      82:8746  $A0, $A0                (82:870C-8752)
    +4  82:8766: for each entry, (e.+2 >> 6) rows from e.+0:
            word cell = $0303 (columns c, c+1)                82:8768-8798
        82:8755: byte $0470[t] |= $80 (8-bit), then 82:8766     82:8755-8763
    +0  82:8799 (up) / 82:87CD (down):
      ws+4 += ws+0                                            82:879B-87A2
      if ws+4 < $100: $0440[2t] = 0; return                   82:87A4-87A7, 87C7-87CC
      ws+4 &= $FF                                             82:87A9-87AC
      up:   ws+6 −= 1, below 0 → P−1; $0440[2t] = $FFFF; T = 82:883E   82:87AE-87C3
      down: ws+6 += 1, ≥ P → 0;     $0440[2t] = 1;     T = 82:8840     82:87E2-87F9
      for each entry e:                                       82:87FB-882A
          y = ws+6 − $10                                      82:882B-882E
          while draw4(e, y, T) succeeds: y += P                82:8831-883B

`82:81A7` clears the column below the top cell, so the scan calls the
placement once per column. `draw4` = `82:8884`, a platform 4 cells wide
and 16 px tall whose top pixel is y px below the top of e.+0's row (k =
y & 7, r = (y & ~7)·8, the row's offset in cells):

    row r     (skipped if r < 0):  word cells +0, +2 = T[k]     82:889A-88BC
    row r+$40 (skipped if < 0):    = $4040 | K                  82:88BD-88D9
    row r+$80:                     = T[k+8]                     82:88DA-88F8
    any row ≥ e.+2 → return C = 1 (stop)                        82:88A2, 88C3, 88DE, 8900
    T entries with shape bits (& $F8F8) get | K                  82:88AD-88B2, 88ED-88F2

`T` = words at `82:883E`: `$4040 $3838 $3030 $2828 $2020 $1818 $1010
$0808` (k = 0..7: bottom 8..1 rows), `$0303 $7878 $7070 $6868 $6060 $5858
$5050 $4848` (k+8: empty, top 1..7 rows), then `$4040`. `82:8840` is the
same table one entry on (the platform drawn one pixel lower). Only the
platform's own rows are written; the rows it leaves were made empty by the
step that crossed into them (k = 0 bottom row `$0303` going up, k = 7 top
row of the lower table going down).

Speed `$80` steps every second frame (**verified**, field `$0F` slot 5:
`$0440[5]` = −1, 0, −1 …, phase `0 → $7F → $7E`); `$A0` steps on 5 of 8
frames. All platforms of all shafts of the slot move together and carry
kind t.

#### Float platforms (`82:86C7` placement)

    +6  82:86C7 (Y = top marker cell; column of n markers; called once
                 per column, 82:81A7 clears the rest):
      ws = 82:815D(Y); e = free entry (a 7th hangs, 82:86DF)  82:86C9-86E7
      e.+0 = Y − $40                                         82:86EA-86EF
      e.+2 = 82:81A7(Y) + $40           ((n+1)·$40)          82:86F1-86F9
      first entry: ws+2 = e.+2;  later entries: e.+2 ≠ ws+2 hangs (82:8707)
    +2  82:8A32: ws+6 = 1        82:8A1D: word $0470+t |= $0080 (16-bit
        read-modify-write), ws+6 = 1                     82:8A34-8A39, 82:8A1F-8A2F
    +4  82:8A3C: for each entry, (ws+2 >> 6) rows from e.+0:
            word cell = $0303                                82:8A3E-8A6F

Per frame (`82:8A70`, `82:8A7E`, `82:8ADB`):

| Handler | `$8C` (bottom limit) | `$8E` (rest speed) | draw / erase | Body |
|---------|------|------|------|------|
| `82:8A70` | `$FFF8` | `$FFC0` | `82:8884` / `82:8902` | 4 cells × 16 px |
| `82:8A7E` | `$FFF8` | 0 | `82:8884` / `82:8902` | 4 × 16 px |
| `82:8ADB` | `$FFD8` | `$0060` | `82:8957` / `82:89E7` | 2 × 48 px |

    $94 = 82:8C82, $96 = erase; old = ws+6                    82:8A87-8A95, 82:8AE7-8AF5
    motion (82:8B72, below)
    if ws+6 ≠ old: draw all entries at ws+6 (82:8C48, T = 82:883E)   82:8A9B-8AAD
    if 82:8B3B(old):                                          82:8AB0-8AB4
        erase at ws+6; ws+6 = old; ws+0 = 0; $0440[2t] = 0;
        draw at old                                           82:8AB6-8AD7 (82:8B16-8B37)

    82:8B72 motion:
      if ($0401 & 7)·2 == 2t and $0400 & $1002:               82:8B76-8B87
          ws+0 += asr($0430, 1) + 8   ($0430 = player vy copy from the
                                       previous player update) 82:8B89-8B9A
      ws+0 += 82:821F()     (line wrapped on kind-t cells)    82:8B9C-8BA6
      ws+0 += 82:8309()     (player on kind t, hand segment)  82:8BA8-8BB2
      ws+0 moves 2 toward $8E, not past it                    82:8BB4-8BD2
      ws+0 = clamp(ws+0, −$80, $80)                           82:8BD4-8BEB
      s = (ws+4 & $FF) + ws+0;  byte ws+4 = s;  d = sext8(s >> 8)   82:8BED-8C06
      max = (ws+2 >> 3) + $8C                                 82:8C08-8C10
      p = ws+6 + d − 8; if p ≥ max (unsigned): p = p < 0 ? 0 : max  82:8C12-8C25
      new = p + 8                                             82:8C27-8C28
      if new ≠ ws+6: erase all entries at ws+6 (JMP ($94) → ($96),
                     returns to 82:8C37)                      82:8C2B-8C34
      $0440[2t] = new − ws+6;  ws+6 = new                     82:8C3C-8C44

`82:8C48` and `82:8C82` are the same loop (the first returns into the
second at `82:8CB0`): for each entry, `$C0 = e.+0`, `$C2 = ws+2 + $40`,
call `($96)(ws+6 − 8)`. Rows at or below `$C2` stop it.

`82:8B3B(old)` (stuck test): C = 0 if `$0400` bit 11 (ladder) or `$0400`
equals ws+6 (`82:8B40-8B4A`; the compare is with the flags word, which
cannot equal a position while bit 15 is set); else `$A4/$A6/$A2 =
$0404/$0406/$0402`, `$A8 = $AA = $A0 = 0`, `JSL 81:8B82`; C = result bit 0
(`82:8B4C-8B6E`). The DP cells are the player's work copies, reloaded at
`80:9794` before they are used.

Line terms (both return `(Σ · f) >> 10`, signed, rounded on bit 7 of the
low product byte, through the PPU multiplier `$211B/$211C → $2134-$2136`,
`82:82C4-8305`; `f = clamp(len − rest − 4, 0, $20)` from `$0602` and
`$0604`, `82:82CF-82ED`; `sin` = `80:8D00` angle then `80:8F0C`,
`81:8000[(a & $3FF)·2]` = 512·sin):

    82:821F: 0 unless $0608 & $C000 == $C000                  82:8223-822C
      for i = n .. 1 (X = $0600 down to $10):                 82:822E-82BA
        i == 1: if ($0509 & 7)·2 == 2t: Σ += sin(node2 − node1)      82:8231-825E
        i ≥ 2:  if node[i].+9 bit 7 and (node[i].+9 & 7)·2 == 2t:
                Σ += sin(node[i+1] − node[i]) + sin(node[i−1] − node[i])  82:8260-82A9
      Σ == 0 → 0                                              82:82BD-82C1
    82:8309: 0 unless ($0401 & 7)·2 == 2t and $0400 bit 1     82:830B-831C
      Σ = sin(node[n] − node[n+1]); Σ == 0 → 0                82:831E-833C
      (the line state is not tested here)

`f` exactly: `d = (($0602 − $0604) ^ $8000) − 4`; `2d <u $40` → `f = d`;
else `f = 0` if bit 14 of `d` is set, `$20` if clear (`82:82CF-82ED`), so
the clamp above holds for `|len − rest − 4| < $4000`. With no line out
`82:8309` uses what the line left (node `n`, `n+1` of `$0600`, `$0602`,
`$0604`):

- A retraction ends with `$0602` = its last value − 8, negative: the
  store at `80:C0DE` comes before the `BMI` to `80:C0CA`. With `$0604 ≥
  $8000` that gives `f = 0`. The rest goes below `$8000` only through the
  reel while hooked on an actor (`$060C > 0` skips the `$8000` floor,
  `80:C5B6-C5C2`), and the hooked-state releases that skip `80:C378-C383`
  (rest `= $0602 ^ $8000`) keep it: the cut, the break and the
  lure-bounce kind jump to `80:C389` (`80:C60C-C618`, `80:C636-C64C`,
  `80:C65E-C663`).
- The catch (`81:9BE9-9BEC`, `TRB $0608` of bit 15) and the solver abort
  (`80:BE93`) end the line with no retraction and leave the last `$0602`
  and `$0604`; `f > 0` if the line was more than 4 px over its rest.
- The cast resets both (`$0604 = $8000`, `$0602 = 0`, `80:BF7C-BF82`).

So a float platform carrying the player gets a term from a line that is
no longer out after a catch or an abort of a stretched line, and after a
retraction only with a negative rest, until the next cast.

Shape routines: `82:8902` writes `$0303` to 4 cells × 3 rows
(`82:8902-8956`); `82:8957`/`82:895E` draw 2 cells × 7 / 5 rows: top
`T[k]`, then full rows `$4040 | K`, bottom `T[k+8]` (`82:8957-89E6`);
`82:89E7`/`82:89EE` write `$0303` to 2 cells × 7 / 5 rows
(`82:89E7-8A1C`).

**Verified** (field `$09`): init position 1 is clamped to 8 by the first
update, so `$0440[6] = $0440[7] = 7` on that frame; velocity then settles at
`$FFC0` with the platforms at the top (`ws+6 = 8`).

#### Switch gate (id `$0C`)

`+2 82:870A` (ws+0 = `$80`, unused; ws+2 replaced by the placement), `+4
82:8A3C`, `+8 82:A484`.

    +6  82:8CBC: m = cell[Y] & 7; 82:86C7                      82:8CBC-8CC5
        b = e.+0 + ws+2 (row below the last marker)            82:8CC8-8CCE
        s = 0; if cell[b−$40+1] == m: clear it, s |= 1          82:8CD6-8CE4
               if cell[b−$40−1] == m: clear it, s |= 2          82:8CE5-8CF2
        e.+2 = s          (the entry's height word now holds s) 82:8CF6
    +0  82:8CF9: $8E = $FFE8, $94 = 82:8C82, $96 = 82:89EE      82:8CFB-8D08
        old = ws+6; 82:8D56; draw all at ws+6 with 82:895E      82:8D0A-8D1E
        if 82:8B3B(old): erase, ws+6 = old, $0440[2t] = 0, redraw   82:8D21-8D46
    82:8D56:
      on = 0
      if $0400 bit 1: for each entry with s = e.+2 & 3 ≠ 0:    82:8D5C-8DA9
          if (col·8 + X[s] − $040C) < W[s] (unsigned) and
             ((e.+0 + ws+2) & $FC0)/8 − $040E < 8 (unsigned): on = 1
      c = byte ws+4                                            82:8DB2
      on:  c = min(c+1, $10), sound $15 when it reaches $10     82:8DB8-8DCC
      off: c = max(c−1, 0),   sound $15 when it reaches 0       82:8DCE-8DDD
      byte ws+4 = c                                            82:8DDF
      lo = (ws+2 >> 3) − $11;  p = ws+6                         82:8DE4-8DEF
      c == $10: p −= 1;  c == 0: p += 1                         82:8DF1-8DFD
      p ≥ 0: p = min(p, lo);  p < 0: p = max(p, $FFE8) (unsigned)   82:8DFE-8E0C
      p ≠ ws+6: $0440[2t] = p − ws+6; ws+6 = p; erase via ($94)  82:8E0E-8E21
      else $0440[2t] = 0                                        82:8E27-8E2C

`X[s]`/`W[s]` are words at `82:8D48 + 2s`/`82:8D4E + 2s`: s = 1 → `$27`,
`$11`; 2 → `$01`, `$11`; 3 → `$27`, `$2F`, i.e. the player's pixel X in
`[col·8+$17, col·8+$27]` (switch right of the column), `[col·8−$0F,
col·8+1]` (left) or both. The erase runs after the new position is stored
(`82:8E16` before `82:8E21`), so a row left by a downward move is not
erased; in both fields that use the gate (`$32`, `$35`) every column has n
= 2, which keeps that row above e.+0, where nothing is drawn. **Verified**
(field `$32`, no one on the switch): the gate settles at p = 7 with rows
6-8 = `$44` and row 9 = `$4C` (t = 4).

#### Pistons (ids `$0E`, `$0F`)

    +2  82:8E2D: ws+0 = $0100, ws+4 = 0, ws+6 = $FFFF            82:8E2F-8E3B
    +6  82:8E4A: m = cell[Y] & 7; 82:86C7                        82:8E4C-8E58
        for j = 1 .. n+2 (row e.+0 + $40(j−1)):                  82:8E5B-8E9D
          if (cell[row+1] ^ m) & 7 == 0:                         82:8E6C-8E75
              cell[row+1] = 0; old = byte ws+5; byte ws+5 = 8j   82:8E77-8E87
              if old ≠ 8j: ws+0 = −ws+0                          82:8E8B-8E93
    +4  82:8E3E (id $0E): ws+$0A = $FFFF; 82:8A3C                 82:8E40-8E47
        82:8F87 (id $0F): ws+0 = −ws+0, ws+6 = (ws+2 >> 3) + 8 (82:8F96-8FAB);
                          ws+$0A = $FFFF; 82:8A3C                82:8F8A-8F93
    +0  82:8EA1 (mode 0, table 82:8860) / 82:8FAF (mode 1, table 82:8872):
        if 82:9013(mode) sets C: return                          82:8EA3-8EA9
        p = ws+6; if d ≥ 0: p −= 1;  p < 0 → return              82:8EAB-8EB5
        k = p & 7; if d ≥ 0: k += 1                              82:8EB7-8EBE
        w = K | Tab[k]; if w & $F8F8 == 0: w = $0303             82:8EBF-8ECF
        each entry: word cells e.+0 + (p >> 3)·$40, +2 = w       82:8ED2, 82:8F5B-8F86
        (ws+$0A is $FFFF from the +4 handler, so 82:8EDE / 82:8FEC always
         return; the BG1 branches 82:8EE0-8F5A, 82:8FEE-9007 are not reached)
    82:9013(mode):
        max = (ws+2 >> 3) + 8 + mode                              82:9019-9025
        s = (ws+4 & $FF) + ws+0;  byte ws+4 = s;  h = s >> 8      82:9027-9033
        h == 0:          $0440[2t] = 0, C = 1                     82:9034-9036, 82:900A-9012
        byte ws+5 ≠ 0:   byte ws+5 −= 1, $0440[2t] = 0, C = 1      82:9039-903B, 82:9008
        new = ws+6 + sext8(h)                                     82:903D-904B
        new < mode (signed): ws+0 = −ws+0; byte ws+5 = $10; new = mode     82:904D-9061
        new ≥ max:           ws+0 = −ws+0; byte ws+5 = $10; new = max − 1  82:9063-9079
        $0440[2t] = new − ws+6; ws+6 = new; d = that; C = 0       82:907A-908B

`Tab` at `82:8860` (k = 0..8): `$0000 $7878 $7070 $6868 $6060 $5858 $5050
$4848 $4040` (empty, top 1..7 rows, full: a block whose bottom edge is at
p); at `82:8872`: `$4040 $3838 $3030 $2828 $2020 $1818 $1010 $0808 $0000`
(full, bottom 7..1 rows, empty: a block whose top edge is at p). Only the
row at p is rewritten; the rows behind the edge stay as the edge left them.
Speed ±`$0100` = 1 px every frame, with a 16-frame stop at each end.

#### Phase plates (ids `$10`, `$11`; kinds t and t+1)

    +2  82:908C: 82:8584 (t < 7, slot t+1 empty)                 82:908C
        ws+0 = $000E; ws+2 = $0012; ws+4 = $0100                 82:9091-90A0
        ws+6 = 82:837D($24)                                      82:90A2-90A8
    +6  82:90AB (Y = first cell of a row run):
        ws = 82:815D(Y); e = 82:8347; n = 82:8177(Y)            82:90AE-90B5
        m = (n+1) >> 1; c = (n+1) & 1                           82:90B8-90BA
        o = 82:8395(4m+6); e.+0 = m; e.+2 = o                   82:90BC-90C8
        $7E:5800+o = Y; $7E:5802+o = c ? ws+2 : −ws+2; $7E:5804+o = $FFFF   82:90CD-90E9
        min(m, 9) BG1 word pairs at $7E:2000+2Y saved to [ws+6] and replaced
        by the first pair — graphics                             82:90EE-9130
    +0  82:9131 (Tab = 82:9274) / 82:9138 (Tab = 82:9296):
        $0440[2t] = 1; $0440[2t+2] = −1                          82:913F-914A
        for each entry (m = e.+0, o = e.+2):                     82:915C-9175
          P = [5804+o]; [5804+o] = P + ws+0                      82:917C-9185
          if ((P ^ P') & $FFF0) == 0:          (no new step)     82:9189-9190
              i0 = word WRAM[$0000 + o]                          82:924E-9250
              m words from cell[i0]: &= $F8F8                    82:9251-9260
              next entry
          a = P' >> 4                                            82:91B1-91B8
          for pair i = 0..m−1 (cells Y+2i, Y = [5800+o]):        82:91B9-9231
              v = a & $FF
              v ≥ $80: word cell = $0303                         82:91BA-91BE, 82:91D2-91DB
              else idx = v < 8 ? v+8 : (v ≥ $78 ? v−$78 : 16)    82:91DE-91F3
                   w = Tab[idx]; if w & $0707: w = (w & $F9F9) + K   82:920D-921B
                   word cell = w                                 82:921D-9220
              a += [5802+o]                                      82:9225-9227
          (tile words of the pairs → BG1 through 82:83FF)        82:91C1-91CD, 82:91FF-9209, 82:9233-924A

The kind fix maps table kind 2 → t and kind 3 → t+1. `82:9274` (id
`$10`): idx 0 `$40` (kind 0); 1-7 shapes 9-15 (top 7..1 rows) → t+1; 8-14
shapes 15..9 (top 1..7 rows) → t; 15 full → t; 16 `$40`. `82:9296` (id
`$11`): idx 0 `$40`; 1-7 shapes 7..1 (bottom rows) → t; 8-14 shapes 1..7 →
t+1; 15 full → t+1; 16 `$40`. Each pair's phase is `(P' >> 4) + i·(±$12)`;
the counter gains `$0E` per frame, so 7 frames in 8 redraw and the 8th
takes the no-step path. **Verified** (fields `$0F`, `$25`): `$0440[6] = 1`,
`$0440[7] = −1` on every frame; `82:924E` runs every 8th frame.

**`82:924E` reads the wrong cell.** `LDA $00,X` (D = 0) takes the word at
WRAM `$0000 + o`, not the run's first cell `$7E:5800 + o` (`82:90D2`).
The pool offsets o (the runs in map order, `4m + 6` bytes each,
`82:90B8-90C2`; the second byte of an actor or door pair is never a
marker, `80:B08A-B107`) are: field `$0F`: o = 0, `$26`, `$44`, `$52`,
`$60`; field `$25`: 0; field `$26`: 0, `$36`; field `$3A`: 0, `$2A` — all
in `$0000-$007F` (the first five match the X logged under "Verification"
below). Reset
clears `$7E:0000-17FF` (`80:8040-806D`). No store in the full listing
addresses `$00-$7F` with D = 0 directly except `STA $08` at `81:BAA4` (an
actor handler; no o is 8 or 7); `80:BD29-BD67` run with D = `$1000+`, the
bank-`$1D` upload with D = `$1900` (`1D:8013-8017`; the other `TCD`s,
`80:8182`, `80:81B4`, `80:DDEE`, load 0).

**The indexed direct-page stores.** The full listing has 1014 of them
(`STA`/`STZ`/`STX`/`STY`/`INC`/`DEC`/`ASL`/`LSR`/`ROL`/`ROR` `dp,X` or
`dp,Y`). Each index was taken back to its sources: within the routine
(through `PHX`/`PLX` pairs), into a callee's returns, up to the direct
callers, and through the indirect calls of the actor definitions
(`81:D3E9`), the `$0A00` definitions (`81:D96E-D992`), the object
structures (`82:A75B`) and the jump tables. Result
(`tools/physcheck/lowdp_stores.py` over the full listing):

| Stores | Index | Why it never addresses `$0000-$007F` |
|--------|-------|--------------------------------------|
| 8 | any | D ≠ 0 (`80:BD29-BD67`, bank `$1D`) |
| 7 | 8-bit | base ≥ `$80` |
| 922 | a constant ≥ `$0280` or a constant with a base ≥ `$80`; pointer arithmetic on node, slot, piece and workspace pointers (`TXA`/`ADC`/`TAX` loops); or a load of `$90`, `$92`, `$94` | the dispatchers put pointers there: `$90` = `$0400` (`80:9736`), actor slot (`81:9AB0`), `$0A00` slot (`81:DA3E`), workspace (`82:80D7`, `82:8141`), node (`80:C88A` …); `$92` = slot (`81:CCCD`, `81:CF03`, on the success exits of `81:CCB4`/`81:D37C` only); `$94` = workspace or block (`82:8070`, `82:9393` …) |
| 77 | read by hand | the callers' value through a carry-set exit that the caller tests (`81:C297` keeps the handler's slot, `81:C0AA`, `81:C1E0`; `81:CC8A`/`81:CEC1` → `$92`); `$0A00` slots from `81:D9AD`/`81:D9C6`/`81:D9DF` (X = `$0A00 + $20k`); the workspace in `$82`/`$84` (`82:8E5B`, `82:86CC`) and an entry pointer (`82:8CD0`); `$02F2` (`$0280-$02E8`, `80:8AAB`), `$1F10` (≥ `$1F00`); `$060C` (a slot, or `$8000 \|` piece: bank-0 ROM); a parent slot in `+$26` (`81:C850`, read at `81:C96F` only while `+$20` bit 14 holds, `81:C959-C969`); bases `$D6`, `$F0`, `$80` |

The writers of `$90` that store small values (`81:CC02`: 2i in the
spawner; `82:807E`/`82:80AC`: t in the object init dispatch; `80:E3A9`: 0)
were followed forward through all calls, returns and those indirect
calls: none reaches a load of `$90` that feeds such a store, except
`81:CC68` on the failure exits of `81:CE49`/`81:CEC1`, after which the
inits skip their stores (`81:CE1A`, `81:CE32`, `81:CEA3`, `81:CEB6`,
`81:CFEF`). So no store in the listing writes `$0000-$007F` with D = 0; the
only direct one is `STA $08` (`81:BAA4`). A Mesen write watch over
`$0000-$007F` from the end of set-up through 1000 frames of fields `$0F`,
`$25`, `$26`, `$3A`, `$08`, `$07` saw no write (`mesen/lowdp_write_probe.lua`,
attract demo with the field replaced at `80:88BB`; `ref/re-physics2/lowdp/`,
again in `ref/re-physics3/lowdp/`), and every `82:924E` read 0 (588 reads).
So `i0 = 0`: on each no-step frame
the kind bits of map row 0, cells 0..2m−1, are cleared, and the plates'
own cells keep their kind. Only field `$26` has a kind there: row 0
columns 0-23 are `$41` (full, kind 1: slot 1 is `$2A`, slippery, lure
bounces) and become `$40` on the first call; the edge copies `$7E:40C0+`
stay `$41` (`80:B15B` ran once). **Verified** (`mesen/phase_row0_probe.lua`,
field `$26`, `ref/re-physics2/row0/row0.txt`): `$41` ×24 at `80:8757`,
`$40` ×24 after the first `82:9251-9262`, 17 frames later; row −1 still
`$41`.

#### Plank bridges (ids `$18`, `$19`; kinds t and t+1)

`+2 82:92B8` = `JMP 82:8584`. Placement allocates one block per row run
and stores its address in a 2-byte entry:

    82:92BB (id $18) / 82:92CB (id $19) → 82:92E8:             82:92BD-92E7
      ws = 82:815D(Y); n = 82:8177(Y)  ($82 = the marker byte, 82:8183)
      m = (n+1) >> 1; m ≥ 13 hangs                              82:92EE-92F4
      m words from cell[Y] = $4040 | $82   (left cell full kind t, right
                                            cell full kind 0; 2m cells, one
                                            past the run when n is odd)  82:92FB-9307
      entry = 82:8363; block = 82:837D(n even ? 8m+6 : 4m+6), zeroed  82:930A-932C
      block.+0 = Y; block.+2 = m; block.+4 = $7FFF              82:932F-9331, 82:92C5-92C8
      id $19: high byte of block.+2 = $80 (n even) / $C0 (n odd) 82:92D5-92DE

Block: `+0` first cell, `+2` m (+ flags), `+4` state (`$7FFF` = nobody on
it, `0..$7F` = the player's quarter-pixel offset on it last frame,
negative = breaking), then plank i at `+6+4i` (y, 1/8 px, 0 = level) and
`+8+4i` (v).

    +0  82:9335: $0440[2t] = 1; $0440[2t+2] = −1               82:9337-9342
        for each block: 82:9391                                 82:9345-935E
    82:9391 (state ≥ 0):
      82:9532: if $0400 bit 1 and row·8 − $040E − 2 < $19 and
               i = ((px − col·8) >> 4) < m:                     82:9537-9576
          state' = ((px − col·8) >> 2) & $7F; v[i] += $20        82:9578-958A
          landing (old state bit 14) and $0430 ≥ $80 (signed):
              break(i); state |= $1000                           82:958E-95AD
      82:968F: lure hooked on cells ($0608 & $C000 = $C000,
               $060C = 0), row·8 − $0502 + $16 < $35 (unsigned) and
               i = (($0500 − col·8) >> 4) < m:                   82:968F-96DF
          v[i] += (sin(($0508 & $FF)·4) · f) >> 8,
          f = clamp(len − rest − 4, 0, $20); ≥ $24 (signed):
          break(i), state |= $1000                               82:95B5-960C
      actors k = 0..11 at A = $0800 + $2A·k with A.+0 bits 15 and 1,
          row·8 − A.+$0E − 2 < $19 and i = (A.+$0C − col·8) >> 4 < m:
          w = $20 − [$81:A.+$1A + $0E]; if w ≥ 0: v[i] += min(w, $30)   82:960E-968E
      player left this frame (old state < $4000, state' = $7FFF):
          v[(state & $7C)/4] = 0 if $040A ≥ 0, else max($040A, −$60)    82:93A9-93D5
      state = state'                                             82:93DF-93E1
      planks i = 0..m−1 (left/right neighbours: 0 at the ends): 82:93E3-952E
          f = (y[i−1] − y[i]) + (y[i+1] − y[i]) + v[i]           82:93FD-940B
          even frames: f moves 1 toward 0, f −= asr(f + $10, 5)   82:940C-9433
          v[i] = clamp(f, −$60, $60)                             82:9435-944C
          y' = y[i] + asr(clamp(v[i], −$20, $20) + 2, 2)         82:944E-9475
          y' within ±$10 of y[i−1] (old) and of y[i+1]           82:9476-94B4
          cells (2 wide, 2 rows at y' row): $883E[y' px & 7],
              $884E[same], kind K if y' moved down a pixel,
              K + $0101 (t+1) if up, 0 if not; the old rows are
              cleared first when the pixel changed               82:94BC-951C
    82:9361 (state < 0): low byte 0 → PIECES 82:97D9 (every frame from
          then on; the RTS at 82:9A0D ends the block's update);
          else state −= 1, low byte reaching 0 → 82:9725 (no plank pass);
          else bit 12 → v[(state >> 8) & $F] += $20; then the plank pass   82:9361-938F
    break(i) = 82:96E2: only if the object id is odd ($19)       82:96E5-96E9
          and state ≥ 0: idx = i (+2 flag $80) or i + 1 ($C0),
          forced into 1..m−1; state = (idx << 8) | $8014          82:96EB-9721
          (20 frames to the break, the plank idx pushed by $20 a frame)
    82:9725: sound $13; every plank's two rows cleared to 0 (82:973C-975B);
          plank i becomes piece i, the 8 bytes at block + 6 + 8i:
          +0 x = (col·8 + 16i)·8, +2 y = plank y + row·64 (1/8 px, field
          coordinates), +4 = 0, +6 = the plank's v   (82:975D-97B6);
          if the lure is hooked on the bridge's cells (82:968F, plank i):
          $060C = $8000 | piece i, $0610 = $0612 = 0, sound 1    82:97B8-97D4

**Pieces** (`82:97D9-9A0D`). Piece j's `+4` holds the sprite direction in
bits 12-15 and the x velocity in bits 0-11, `+6` the y velocity (both
in 1/64 px). With the break index k (1..m−1, `82:96E2-9721`) pieces
0..k−1 hang from the bridge's left end, pieces k..m−1 from its right end.
col/row are those of the block's first cell (`+0`).

    82:97D9 (X = $94 = block, $8E = m from 82:9395-939A):
      if ($0608 & $C000) = $C000 and $060C bit 15:              97DB-97E9
          d = ($060C & $7FFF) + 6 − block    (8j + 12 for piece j)   97EB-97F3
          if d ≥ 0 and (d >> 3) <u m (byte CMP $02,X): $96 = d >> 3; PULL   97F5-9807
      $82 = k; ($C0, $C2) = (col·64 − 64, row·64); $C4 = $FFFF     9809-9828
      for j = 0 .. m−1 (X = block + 8j; p = piece j):          982A, 9A00-9A0A
        $82 −= 1               (≥ 0: j < k, left chain; < 0: right chain)
        HOOK: if ($0608 & $E000) = $A000 (flying)
                 and $0500 − (p.x >> 3) and $0502 − (p.y >> 3) are both 1..16
                 and 81:8800((p.x >> 3) + 8, (p.y >> 3) + 8) = 0:
              $0608 = ($0608 & $9FFF) | $4000; $060C = $8000 | p;
              $0610 = $0612 = 0; sound 1                       982C-988F
        anchor (ax, ay):
          left chain:              ($C0, $C2)                  9893-989F
          right chain, j = m−1:    (col·64 + 128m − 64, row·64); $C4 = $FFFF   98A1-98D1
          right chain, j < m−1:    (piece j+1).x, .y           98D3-98D9
        dx = p.x + sext9(((p.+4 + 4) >> 3) & $1FF) − ax     ($88)   98DB-98F5
        dy = p.y + asr(p.+6 + 4, 3) − ay                    ($8A)   98F8-990E
        L = 80:8C30(dx, dy)                                    9910-9915
        ($C0, $C2) = (p.x, p.y)               (before the move)  9917-991D
        if $C4 ≠ 0: L = 2·L;  $C4 = 0                          991F-9927
        if L = $80: p = (ax + dx, ay + dy)                     9928-993B
        else:
          p.x = ax ± (((|dx| & $FF) << 7) | $20) / (L & $FF)   (± = sign of dx;
                $4204 / byte $4206, quotient $4214)            993E-996C
          p.y = ay ± (((|dy| & $FF) << 7) | $20) / (L & $FF)   996E-999C
          p.+4 bits 12-15 = ((80:8D00(p.x − ax, p.y − ay) + $20) >> 6) & $F,
                            bit 15 flipped on the right chain   999E-99CA
        if $0250 bit 0 clear:                                   99CC-99FE
          p.+4 bits 0-11 = 7·(p.x − $C0);  p.+6 = 7·(p.y − $C2) + $18

    PULL (82:9A0E; $96 = j + 1 for the hooked piece j, X = block; the
          LDA $0508,X at 9A0E is overwritten at once):
      g = clamp(len − rest − 4, 0, $20) >> 3   (0..4; len = $0602, rest = $0604 − $8000)   9A11-9A33
      (c, s) = 80:8F18(($0508 & $FF)·4)                    (cos, sin)  9A35-9A3D
      px = (c·g) >> 8; py = (s·g) >> 8   (word $2135 of the Mode 7 products)  9A41-9A6B
      k ≥ j + 1 (left chain):  pieces j, j−1, …, 0
      else:                    pieces j, j+1, …, m−2             9A6D-9AA4
      each: p.+4 bits 0-11 += px (bits 12-15 kept); p.+6 += py;
            px −= asr(px + 2, 2); py −= asr(py + 2, 2)           9AA6-9AEE

So each piece is put one link from its neighbour's position at the start
of the frame (the left neighbour's saved before its move, the right one
not yet moved), along the direction to its own position plus its velocity:
16 px (L = `$80` in 1/8 px) between pieces, 8 px (L doubled) between an
end piece and its anchor, which lies 8 px left of the bridge's left end or
of its right end. The velocity is 7 × the last move every second frame
(applied as `asr(v + 4, 3)`, 7/8 of it) plus `$18` down. The pull adds the
line direction (lure angle `$0508`) scaled by the stretch to the hooked
piece and, ¾ per piece, to the pieces on the free side of it.

Quirks for a port: the divisor is the low byte of L or 2L (an end piece
exactly 16 px from its anchor gives 2L = `$100`, divisor 0) and only the
low byte of `|dx|`, `|dy|` enters the dividend; the last piece (m−1) never
gets the pull and hooking it gives none (the `j + 1 <u m` test), and the
right chain's pull stops at m−2. The pieces need 8m+6 bytes, which the placement allocates only
for n even (`82:930D-9318`); an id `$19` run with n odd would put its pieces
4m bytes past its block, but field `$24`, the only one with id `$19`, has
n even (block `$800A` below). Nothing ends the piece phase. Read from the
code only: no logged run broke a bridge (`82:9725-9AF0` are not in the
24000-frame census).

The pieces have no cells after `82:9725` (only the lure interacts with
them). **Verified** (fields `$0E`, `$24`): blocks `$0367/4/$7FFF`,
`$0412/8/$7FFF` and `$0412/$800A/$7FFF` at set-up; the set-up cells `46 40`
become `$40` / `$03` rows after the first plank pass; `$0440[6] = 1`,
`$0440[7] = −1` every frame.

#### Hidden exit door (id `$28`)

`+6 82:86C7` (one entry per column), no `+2`/`+4`, `+8 82:A484`.

    +0  82:A382: ws+6 = $10                                      82:A388-A38B
        ($90 = ws is never negative, so the BMI at 82:A386 is not taken)
        if $0202 bit 1 clear: return                             82:A38D-A393
        ws+0 = $FFFF                                             82:A395-A39A
        for each entry: entry cleared; word cell[e.+0 + $40] = $0002
            (the top marker cell becomes 2 = door); $04C2 ≠ 0 hangs;
            $04C2 = e.+0 + $40 (exit door 0)                     82:A39C-A3C2

Door 0 leads to record byte `$21` (docs/fields.md). The only setters of
`$0202` bit 1 (`LDA #$0002; TSB $0202`; none in `build/um.lst`, both in a
listing with `tools/um_entries_static.txt`) are in two actor handlers,
and the fields whose actors run them are exactly the four fields with
the door object:

- `81:B8D2-B8D5` in `81:B849`, the handler of actor type `$30`
  (definition `81:D7DC`; slot 1 with one spawn cell in fields `$08` and
  `$3B`, door in slot 7). `+$22` grows by 2 each time the actor reaches
  x ≥ `$7C00` (`81:B92D-B934`, `81:B9A8-B9AF`). On the floor in the other
  mode (`$A0` bits 0 and 1, `81:B849-B85E`), when its `+$20` timer runs
  out with x < `$4000` (`81:B8AD-B8B4`) and `+$22 ≥ $0C`
  (`81:B8B6-B8BB`): `$A8 = −$60`, `$AA = −$200`, the score gains
  `def[$10]` (`JSL 80:E820`), `$0202 |= 2` (`81:B8BD-B8D5`).
- `81:C76C-C76F` in `81:C731`, shared by actor types `$39` (handler
  `81:C725`, word list `81:C677`, field `$3D`) and `$3B` (`81:C72C`,
  `81:C67D`, field `$3C`), each in slot 1 with one spawn cell. The actor
  starts when the player stands on kind-7 floor (`$0400 & $0702 = $0702`,
  `81:C733-C74A`). Each time it is the only occupied actor slot (`$026B =
  1`, `81:C753-C759`) with nothing left to make (`+$26 = 0`,
  `81:C74C-C750`) it takes the next word of its list (`+$20 += 2`,
  `81:C75E-C768`): `$0006`, `$6007`, 0 (type `$39`) or `$0006`, `$6207`,
  `$6308`, 0 (type `$3B`). A non-zero word's low nibble is the number of
  actors it then makes, one every `$1F` frames, of the next slot's type
  (`81:C797-C79C`, `81:C7E5-C7F1` → `81:CC8A`, `81:C857`); the zero word
  sets `$0202 |= 2`, frees the actor (`$A0 = 0`) and adds `def[$10]` to
  the score (`81:C76C-C779`).

#### Unused structures

No field record uses ids `$0A`, `$1C-$1F`, `$23`, `$24`, `$27` (table
"Fields" below). `$0A` (`82:A836`) and `$27` (`82:A953`) are the float
platform with rest speed 0 and the down lift with P = `$180`. The others,
reduced from the code only (no field reaches them; not run on an
emulator):

- **Crumbling floor, whole run** — `$1C` (`82:A8BD`: `+0 82:9B0A`, `+6
  82:9AF1`, `+8 82:A554`) and `$1D` (`82:A8CC`: `+0 82:9B03`, same `+6`,
  `+8 82:A57D`). Placement `82:9AF1` is the bridge's `82:92E8` with `$82` =
  the word of the marker cell and its right neighbour, so the run becomes
  m words `$4040 | marker | (right neighbour << 8)` (full, kind t in both
  cells of a run longer than 1), with a block `+0` first cell, `+2` m,
  `+4` = 0 and a 4-byte entry per pair (`82:9AF1-9B02`). Per frame
  (`82:9B0F`): `$C0 = $10` when the player stands on kind t (`$0400` bit 1,
  `($0401 & 7)·2 = 2t`, `82:9B13-9B27`); `$C2` = `82:821F()` (the line term
  on kind-t cells) when ≥ 6, else 0 (`82:9B29-9B34`). A block at rest
  (state 0) is set off (state = `$1E`) by the player inside `82:83B2`'s box
  (on the floor, pixel y 12-16 px above the block's row, pixel x from 8 px
  left of the block to 8 px past it, `82:83BB-83F9`) or by a line node of
  kind t (node 0's hook-cell kind, a corner's pivot kind; nodes 0..n) whose
  point `+$C/+$E` is in the block's cell row and column span
  (`82:9B5A-9BC6`). It shakes for 30 frames (pair `+6` = 0/8 alternating,
  `82:9BD4-9BE9`), then all its cells are cleared to 0 and the pairs fall:
  each frame v + 1 (`$24` → `$20`) is added to y until every pair has y ≥
  `$300`, then the block is done (state `$FFFE`, `82:9BF2-9C6E`). `$1D`
  also redraws BG1 (`82:9C71` → `82:84C2`).
- **Crumbling floor, per pair** — `$1E` (`82:A8DB`: `+0 82:9CAF`, `+4
  82:9C84`, `+6 82:9AF1`, `+8 82:A554`) and `$1F` (`82:A8EA`: `+0 82:9CA8`,
  same, `+8 82:A630`). `+4` sets every pair's `+8 = $8000` (at rest,
  `82:9C84-9CA7`). Same `$C0`/`$C2` (`82:9CB4-9CD9`); the pairs under the
  player's pixel x − 7 and x + 6 (`82:9D0D-9D35`) and the pair under a
  kind-t node (`82:9D82`) start a 30-frame countdown (`+8 = $801E`, only
  from rest, `82:9E19-9E38`); at its end the pair's two cells are cleared
  and it falls from v = −4 (`82:9DA5-9DC5`, `82:9DD4-9DF8`) until y ≥
  `$300`; when all m pairs are down the block stops (state bit 15,
  `82:9DFA-9E0C`). `$1F` also redraws BG1.
- **Track and columns** — `$23` (`82:A926`: `+0 82:A0A3`, `+4 82:A075`,
  `+6 82:9E62`) works with `$24` (`82:A935`: `+0 82:A185`, `+2 82:A17E`) in
  the next slot. `82:9E62` takes the rest of the `$7E:5800` pool
  (`82:8395`), and for each 2 × 2 block of marker t (`82:9E7F-9EA4`) clears
  it and follows a track of marker-t cells in the four directions (offsets
  `82:A06D`; the nearest first, ties pushed on a branch stack at
  `$D4/$D6`, at most 11, `82:9ED6-9FE2`), clearing them. For each track cell
  with a marker 1-7 (k) below it the pool gets `$8000 | k << 12 | c`, c the
  first cell of shape ≥ 1 found from there going down (k = 1) or up (k = 2;
  `82:A20F[2k]` bit 15), `82:9FEB-A05D`; branch links are `$1000 | offset`,
  the end of a path 0. Per frame `82:A0A3` counts each path down; at 0 it
  hands the next pool word to the next slot's workspace (`82:A147`: `$90 +
  $20`) and waits `82:A20F[2k]` low byte (`$30`) frames (`82:A0D3-A146`).
  `82:A185` sets `$0440[2(t−1)] = −1` (through `STA $043E,X`) and
  `$0440[2t] = 1` for its slot t, then grows each entry's 2-cell-wide column
  out of c by 1 px per frame (`82:A1CF[2k]` = `∓$40`, 64 per pixel):
  k = 1 upward with kind t − 1, k = 2 downward with kind t, the partial cell
  from `82:A23F`/`82:A22F`, the cells behind made full (`82:A19A-A1C4`,
  `82:A24F-A37F`); a column stops, its entry freed, after 8 cell rows or at
  a solid cell (`82:A2DA-A32D`). `+2 82:A17E` hangs only for slot 0. The
  columns are never removed.

#### Effect table

| Ids | Structure | +0 / +2 / +4 / +6 / +8 | Kind t |
|-----|-----------|------------------------|--------|
| `$00` | — | — | no object (`81:ED46`) |
| `$01-$04 $0D $12-$17 $1A $1B $25 $3C-$3F` | `82:A7DC` | `85EE` / `85BA` / – / – / – | `$0450 = $0020` (0.5 px/frame right) |
| `$05` | `82:A7EB` | – / `85C5` | `$0450 = $FFE0` |
| `$06` | `82:A7FA` | – / `85D0` | `$0450 = $0040` |
| `$07` | `82:A809` | – / `85DB` | `$0450 = $0020`, `$0470 = $80` (hazard) |
| `$08` / `$09` | `82:A818` / `A827` | `8799`/`87CD` / `870A` / `8766` / `866A` / `A3FC` | lift up / down, speed `$80`, P = `$60`; `$0440 = ∓1` on step frames |
| `$26` / `$27` | `82:A944` / `A953` | same, `+2 8719` | P = `$180` |
| `$2C $30 $36` / `$2D $31 $37` | `A99E A9DA AA34` / `A9AD A9E9 AA43` | same, `+2 8728` | P = `$80` |
| `$2E` / `$2F` | `82:A9BC` / `A9CB` | same, `+2 8728`, `+4 8755`, `+8 A3C3` | P = `$80`, `$0470[t]` bit 7 set (hazard) |
| `$32` / `$33` | `82:A9F8` / `AA07` | same, `+2 8737`, `+4 8755`, `+8 A3C3` | P = `$80`, `$0470[t]` bit 7 set (hazard) |
| `$3A` / `$3B` | `82:AA70` / `AA7F` | same, `+2 8746` | speed `$A0`, P = `$A0` |
| `$20 $21 $34 $35 $38` | `A8F9 A908 AA16 AA25 AA52` | `8A70` / `8A32` / `8A3C` / `86C7` / `A484` | float 4×16 px, rest speed `$FFC0`; `$0440` = px moved |
| `$39` | `82:AA61` | `8A70` / `8A1D` / … | same + `$0470[t]` bit 7 set (hazard) |
| `$0A` | `82:A836` | `8A7E` / `8A32` / … | float, rest speed 0 (unused) |
| `$0B` | `82:A845` | `8ADB` / `8A32` / `8A3C` / `86C7` / `A484` | float 2×48 px, rest speed `$60` |
| `$0C` | `82:A854` | `8CF9` / `870A` / `8A3C` / `8CBC` / `A484` | switch gate 2×32 px |
| `$0E` / `$0F` | `82:A863` / `A872` | `8EA1`/`8FAF` / `8E2D` / `8E3E`/`8F87` / `8E4A` / `A6A0`/`A6F8` | piston edge from above / below, 1 px/frame |
| `$10` / `$11` | `82:A881` / `A890` | `9131`/`9138` / `908C` / – / `90AB` / – | phase plates; `$0440[t] = 1`, `$0440[t+1] = −1` |
| `$18` / `$19` | `82:A89F` / `A8AE` | `9335` / `92B8` / – / `92BB`/`92CB` / `A4EC`/`A50E` | plank bridge (`$19` breaks); `$0440[t] = 1`, `[t+1] = −1` |
| `$22` | `82:A917` | – / – / `9E57` | `$0470 = $4C` (current, no slope nudge, slippery) |
| `$28` | `82:A962` | `A382` / – / – / `86C7` / `A484` | hidden exit door (`$0202` bit 1) |
| `$29` | `82:A971` | – / `8599` | `$0470 = $80` (hazard) |
| `$2A` | `82:A980` | – / `85A4` | `$0470 = $60` (lure bounces, slippery) |
| `$2B` | `82:A98F` | – / `85AF` | `$0470 = $A0` (hazard, lure bounces) |
| `$1C $1D` / `$1E $1F` | `A8BD A8CC` / `A8DB A8EA` | `9B0A 9B03` / – / – / `9AF1` / `A554 A57D`; `9CAF 9CA8` / – / `9C84` / `9AF1` / `A554 A630` | crumbling floor, whole run / per pair (unused) |
| `$23` + `$24` | `A926` / `A935` | `A0A3` / – / `A075` / `9E62` / –; `A185` / `A17E` | track of growing columns, kinds t−1 / t (unused) |

`+8` handlers (`82:A3C3-A75A`) only build sprites through `81:E811` /
`81:EAFE` (OAM buffer `$1BE0+`, `$1DE0+`, `$027C`); no other store.

#### Writers of `$0440-$047F`

Every store to `$0440-$047F` in the traced listing (the build listing plus
all 64 structures' handlers as entries; absolute, indexed and long forms;
no immediate pointing into `$0440-$047F` is used as a pointer — `#$0440`
at `80:E4B1`, `82:ABC4`, `82:ACD9` are VRAM addresses):

| Store | Routine | Ids |
|-------|---------|-----|
| `82:803E 8041 8044 804E 8051` | `82:8037` clear | all |
| `82:811D` (`$0478`, 8-bit), `82:812D` (`$0460`) | `82:80F3` | all |
| `82:85C1` / `85CC` / `85D7` / `85E2 85EA` (`$0450`, `$0470`) | `82:85BA`/`85C5`/`85D0`/`85DB` | `82:A7DC` ids, `$05`, `$06`, `$07` |
| `82:85A0` / `85AB` / `85B6` (`$0470`) | `82:8599`/`85A4`/`85AF` | `$29`, `$2A`, `$2B` |
| `82:8760` (`$0470`, 8-bit) | `82:8755` | `$2E $2F $32 $33` |
| `82:87BD 87C9 87F3` (`$0440`) | `82:8799`, `82:87CD` | lifts |
| `82:8A27` (`$0470`) | `82:8A1D` | `$39` |
| `82:8ACA 8B2A 8C44` (`$0440`) | `82:8A87`, `82:8ADB`, `82:8B72` | floats |
| `82:8D39 8E1A 8E29` (`$0440`) | `82:8CF9`, `82:8D56` | `$0C` |
| `82:900E 9085` (`$0440`) | `82:9013` | `$0E $0F` |
| `82:9144 914A` (`$0440[t]`, `[t+1]`) | `82:9131`/`9138` | `$10 $11` |
| `82:933C 9342` (`$0440[t]`, `[t+1]`) | `82:9335` | `$18 $19` |
| `82:9E5E` (`$0470`) | `82:9E57` | `$22` |
| `82:A18C A192` (`$0440[t−1]`, `[t]`) | `82:A185` | `$24` (unused) |

No object handler writes the player (`$0400-$043F`), the water cells
(`$0BB0-$0BBF`) or the node array. Line state is written only by id `$19`
after it breaks (`82:97C8-97CE`, `82:9872-9889`). Sounds: `$15`
(`82:8DBD`, `82:8DD1`), `$13` (`82:9727`), 1 (`82:97D1`, `82:988C`).

#### Fields

Computed from the records (`81:F218`, bytes `$14-$1A`) with
`tools/physcheck/field_objects_table.py`:

| Fields | Slots 1-7 | Kind t = slot t |
|--------|-----------|-----------------|
| `00 11 13 15 17-1B 1D-23` | `00 00 00 00 00 00 04` | 7: conveyor +`$20` |
| `01` | `00 00 00 00 06 05 04` | 5: conveyor +`$40`; 6: −`$20`; 7: +`$20` |
| `04` | `00 00 00 00 00 00 22` | 7: current + slippery |
| `06` | `29 22 00 00 00 2D 2C` | 1: hazard; 2: current + slippery; 6: lift down P=`$80`; 7: lift up |
| `07` | `00 00 00 00 00 2D 2C` | 6: lift down P=`$80`; 7: lift up |
| `08` | `00 00 00 00 00 00 28` | 7: hidden door |
| `09` | `00 00 00 00 00 20 21` | 6, 7: float platforms |
| `0B` | `00 00 00 00 00 00 0F` | 7: piston from below |
| `0C` | `29 00 00 00 00 0E 0F` | 1: hazard; 6: piston from above; 7: from below |
| `0D` | `29 00 00 00 00 00 00` | 1: hazard |
| `0E` | `00 00 00 00 00 18 00` | 6: plank bridge |
| `0F` | `29 00 00 00 2C 11 00` | 1: hazard; 5: lift up P=`$80`; 6: phase plates (floor) |
| `10` | `00 00 00 00 00 34 34` | 6, 7: float platforms |
| `14` | `29 00 00 00 07 05 04` | 1: hazard; 5: conveyor +`$20` + hazard; 6: −`$20`; 7: +`$20` |
| `16` | `00 00 00 26 26 09 08` | 4, 5: lift up P=`$180`; 6: lift down P=`$60`; 7: lift up P=`$60` |
| `1C` | `29 00 00 00 00 2F 2E` | 1: hazard; 6: lift down + hazard; 7: lift up + hazard |
| `24` | `00 00 00 00 00 19 00` | 6: plank bridge (breaks) |
| `25` | `2A 00 00 0B 30 10 00` | 1: slippery + bounces; 4: float 2×48; 5: lift up P=`$80`; 6: phase plates (ceiling) |
| `26` | `2A 00 00 00 00 10 00` | 1: slippery + bounces; 6: phase plates (ceiling) |
| `29` | `00 29 00 00 00 3B 3A` | 2: hazard; 6: lift down P=`$A0`; 7: lift up P=`$A0` |
| `2A` | `00 29 00 00 00 38 38` | 2: hazard; 6, 7: float platforms |
| `2B` `31` `33` | `2A 00 00 00 00 00 00` | 1: slippery + bounces |
| `2C` | `00 29 00 00 00 00 00` | 2: hazard |
| `2D` | `00 29 00 00 00 38 39` | 2: hazard; 6: float; 7: float + hazard |
| `2E` | `00 00 00 00 00 04 05` | 6: conveyor +`$20`; 7: −`$20` |
| `32` | `29 00 00 0C 0C 0C 00` | 1: hazard; 4, 5, 6: switch gates |
| `34` | `2A 29 2B 00 00 33 32` | 1: slippery + bounces; 2: hazard; 3: hazard + bounces; 6: lift down + hazard; 7: lift up + hazard |
| `35` | `00 00 00 00 0C 30 31` | 5: switch gate; 6: lift up P=`$80`; 7: lift down |
| `36` | `00 29 00 0F 0E 00 00` | 2: hazard; 4: piston from below; 5: from above |
| `37` | `00 29 00 0F 0E 36 37` | 2: hazard; 4: piston from below; 5: from above; 6: lift up P=`$80`; 7: lift down |
| `38` | `00 00 00 00 00 37 00` | 6: lift down P=`$80` |
| `39` | `00 00 00 35 35 35 00` | 4, 5, 6: float platforms |
| `3A` | `00 00 00 00 00 10 00` | 6: phase plates (ceiling) |
| `3B` | `00 00 00 00 00 00 28` | 7: hidden door |
| `3C` | `00 00 00 28 04 05 00` | 4: hidden door; 5: conveyor +`$20`; 6: −`$20` |
| `3D` | `00 00 00 00 00 28 00` | 6: hidden door |
| `3E` | `29 00 00 00 00 00 00` | 1: hazard |

No objects: fields `02 03 05 0A 12 27 28 2F 30 3F`.

#### Verification

`mesen/gimmick_probe.lua` (forces the field at `80:88BB` like
`mesen/comp_probe.lua`, dumps at `80:8757` and per frame; output in
`ref/re-physics/gimmicks/`, run again into `ref/re-physics3/gimmicks/`),
fields `$0F $25 $32 $0E $24 $09 $08 $04`, 240 frames each:

- set-up: `$0470` bytes (`$0471 = $80` in `$0F`/`$32`, `$60` in `$25`,
  `$0477 = $4C` in `$04`), workspace constants of every init handler,
  entries (`e.+0` = row above the marker top, `e.+2` = `(n+2)·$40`,
  `(n+1)·$40` or the switch sides), the bridge blocks — all as read;
- per frame: lift steps and phase, float first-frame clamp, phase-plate
  and bridge `$0440` constants, gate rest cells (above);
- `82:924E`: X = pool offsets `0, $26, $44, $52, $60` (field `$0F`) and 0
  (`$25`), word `WRAM[$0000+X]` = 0 in all 68 calls, every 8th frame.

### Collision geometry

Both the move routine `81:8B82` and the body test `81:89C0` use the same
body box (derived in the pseudo-code below):

- columns `x0 .. x0+13` px, with `x0 = A4 - $1C0` (7 px left of `A4`);
  `A4`'s own pixel column is `x0 + 7` (the "centre column");
- rows `y .. y+26` px, with `y = A6 - $340 - A2` (10.6, `$4000` bias,
  13 px above `A6` less the foot offset); the row the body stands on is
  `y + 27`. `81:89C0` tests one row more at the top (`y-1 .. y+26`).

So on flat floor (`A2 = 0`) the floor's top pixel row is `A6`'s pixel
row + 14; in the air (`A2 = $40`) `A6` sits 1 px lower relative to the box.

Notation in the pseudo-code: all arithmetic is 16-bit and wraps (carry out
dropped) unless a step says otherwise; `<u`, `≥u` are unsigned compares;
`cell(i)` is the byte at `$7E:4000 + i` and `cellF(i)` the byte at
`$7E:4100 + i` (24-bit sums: a long `,X` operand carries into the bank);
`9908[i]`, `99C8[i]` … are bytes of the bank `$81` tables, `word T[i]` a
16-bit read (`T[i] | T[i+1] << 8`); `shape8(b) = b & $F8`.

### Pixel queries

All are `JSL` entries in bank `$81` that start with `REP #$30` and return
with M = 0, X = 0. `81:8800-88CF` read the tables with long operands
(`$8199C8,X`, `$818850,X`); `81:8924` and `81:89C0` set DB = `$81`
(`PHB/PHK/PLB`) and restore it.

`solid(b, r, c) = 99C8[shape8(b) | r] & 8850[c]` (the reads at `81:8841`,
`81:8897`, `81:8915` are words; `AND #$FF` at the end drops the high byte).

**`81:8800`** — X, Y = pixel x, y; X and Y preserved; A = 0 / non-zero.
Callers `80:932F` (ladder), `80:C524`, `80:D343-DACC` (line and lure).

    8802-8803  push X, Y
    8804-8814  y' = Y                   if Y <u $200
               y' = $FFFF (row -1)      if Y ≥u $8000   (ASL: C = 1; 0 − 0 − 0 = 0; DEC)
               y' = $0200               otherwise       (C = 0: $FFFF & $0201 = $0201; DEC)
    8815-8816  y' = y' + $20                             (4 border rows at $7E:4000)
    8819-8834  i = ((y' & $FFF8) << 3) | ((X & $1F8) >> 3)
    8835-8849  A = solid(cell(i), y' & 7, X & 7)
    884A-884F  pull Y, X; A &= $FF; RTL

Any negative Y reads pixel row −1, any Y from `$200` to `$7FFF` reads row
512 (the first border row below the map); X is taken modulo 512.

**`81:8858`** — as `81:8800` (`8858-889C`, same clamp and index), but it
does not save X and Y: on return **X = the word at `$7E:4000 + i`** (low
byte = the cell, high byte = the cell to its right) and **Y = `y' & 7`**
(`888F` stores the word over the stacked row offset, `88A0-88A1` pull
both). Callers mask X with `AND #7` for the kind (`80:956D`).

**`81:88A6`** — X, Y = pixel; A = cell byte from the map proper.

    88A8-88B2  y' = Y if Y <u $200; 0 if Y ≥u $8000; $FFFF otherwise
    88B5-88BB  r = (y' & $1F8) << 3                       (row 0..63; the $FFFF case gives row 63)
    88BC-88C5  i = r | ((X & $1F8) >> 3)
    88C6-88CE  A = cellF(i) (& $FF); X = i; Y = r; RTL

**`81:88CF`** — X = 10.6 x, Y = 10.6 y (`$4000` bias); A = solid pixel.

    88D1-88E3  t = Y − $4000
               if t ≥u $8000: t = 0 if bit 14 of t is set (above the field), else $7FC0 (pixel 511)
               (ASL ASL leaves bit 14 in C; LDA #0, SBC #0 gives 0 or $FFFF; AND #$7FC0)
    88E6-88EA  r = (t >> 6) & 7
    88EE-88F3  ro = (t & $7E00) >> 2                      (row × $80)
    88F5-88FC  c = (X >> 6) & 7
    88FD-8905  i = (((X & $7E00) >> 8) | ro) >> 1       (row × 64 + column; X bit 15 ignored)
    8906-891A  b = cellF(i); A = solid(b, r, c)
    891E-8923  X = b; Y = r; A &= $FF; RTL

**`81:8924`** — X, Y in 10.6: any solid pixel in one pixel row over the
body's 14 columns. Only caller `80:AC93` (crushed death, `80:AC0A`).

    8929-892E  x0 = X − $1C0
    892F-8941  t from Y as 81:88CF
    8944-8963  r = (t >> 6) & 7; c = (x0 >> 6) & 7; i = (((x0 & $7E00) >> 8) | ((t & $7E00) >> 2)) >> 1
    8964-899F  A = (99C8[shape8(cellF(i))   | r] & 89A8[c])
                 | (99C8[shape8(cellF(i+1)) | r] & 89B0[c])
                 | (99C8[shape8(cellF(i+2)) | r] & 89B8[c])
    89A1-89A7  Y = r; A &= $FF; RTL

The three masks select pixels `x0 .. x0+13` of that row for every `c`.
x0 is not clamped (`X < $1C0` wraps to column 63).

**`81:89C0`** — body box test on the work copy `$A2/$A4/$A6`: A = `$FFFF`
(blocked) or 0, Z set accordingly. Callers `80:93FA` (ladder exit),
`80:9D71`, `80:9D9A` (ledge grab), `81:CE6B` (actor placement). Scratch
`$80`, `$82`, `$84-$87`, `$8C`, `$8E`.

    89C5-89CE  top = A6 − $4380 − A2                     ; $8E, unbiased: body row y − 1
    89D0-89D5  ro = (top & $FE00) >> 3                   (row × 64 from $7E:4100)
    89D6-89E5  if ro ≥u $1000:                           (top ≥ $8000)
                   top = 0
                   ro = $FF00 if ro ≥u $1800 (top above pixel 0) else $1000 (top ≥ pixel 512)
    89E8       $82 = ro
    89EA-89F5  x0 = A4 − $1C0; if x0 ≥u $7CC0: return $FFFF   ; $8C (also A4 < $1C0)
    89F7-89FE  $82 |= (x0 >> 9) & $3F                    ; i
    8A00-8A12  r = (top >> 6) & 7; m4 = 8B4C[4r]; m3 = 8B4C[4r+1]; m0 = 8B4C[4r+2]   ; $84, $85, $86
    8A14-8A21  c = (x0 >> 6) & 7 (pushed); $80 = $9908 + c
    then, A 8-bit, with v(k) = 9908[shape8(cellF(i + $40k)) + p] | 9908[shape8(cellF(i + $40k)) + q]
    and masks M = (m0, $FF, $FF, m3, m4) for k = 0..4 — blocked if any v(k) & M[k] ≠ 0:
    8A2A-8A7C  left cell:   p = c, q = 7
    8A7E-8A89  i += 1; a = c + 5; if a <u 8 → last cell with a
    8A8B-8AE1  middle cell: p = 0, q = 7
    8AE3-8AEA  a = (c + 5) & 7; i += 1
    8AEB-8B40  last cell:   p = a, q = 0
    8B42-8B48  return 0

Coverage: columns `x0 .. x0+13` (left cell from `c`, last cell up to
column `(c+5) & 7`; testing only the two end columns of each cell equals
testing all of them because of the column chain of `81:9908`, see
"Collision tables" below) and 28 rows from
`top` (`(8 − r) + 16 + min(r+4, 8) + max(r−4, 0) = 28`). The bank
carry matters when `top` is above pixel 0: `cellF($FF00 + col)` is
`$7F:4000 + col`, so the five rows read are `$7F:4000-$7F:413F`, not the
border rows at `$7E:4000`. Bank `$7F` is cleared at reset
(`80:8061-806D`) and nothing else writes it: a byte search of the code
banks (`$80-$82`, `$9D`) for long stores (`8F`/`9F` with bank byte `$7F`),
block moves into `$7F` and `LDA #$7F / PHA / PLB` finds only `80:8067`
(the matches at `80:AD7E`, `80:AD9A`, `80:ADF3`, `80:AE09` are operand
bytes of `LDA $8F8040,X`), and the listing has no `STA [dp]` and no
`$2180-$2183` access. In the full listing (`tools/physcheck/bank7f_writers.py`):
the only long store into `$7F` is `80:8067`; the 18 block moves write
banks `$7E`, `$00` and `$70`; and no absolute store can reach `$7F`
through the data bank, because no `PLB` can load `$7F`. Of the 137 `PLB`s,
76 pull a `PHK` (banks `$80`, `$81`, `$82`), 22 a `PHB` in the same
routine and 31 the `PHB` at the routine's entry (epilogues such as
`80:81A8`, `81:8B44`, `81:8FF6`, `81:9622`, `81:E903`, `82:84BC`), 7 an
immediate (`$7E` at `80:ACBC`, `82:8407`; `$81` at `80:B14F`; `$70`,
`$00`, `$1D` ×2), and `80:8F3C` the bank byte `$82` of the decompressor's
source pointer, which `80:AF87`/`80:AFE9` set from the field record
(bytes 0-2) and the theme stream table `80:AE81`, ROM banks; `80:8F34-9021`
and its callbacks (`80:AEBE`, `80:AED3`, `80:AEE8`) store only to the direct
page and with `STA $7E0000,X`. So such a box reads as free whatever the map holds. With `top` at or below pixel 512 the rows are
`$7E:5100-$7E:523F`; row 4 (`$7E:5200`, the CGRAM shadow) is masked by
`m4 = 0` (r = 0), so it never blocks.

**`81:8B6C`** — the move with the work flags updated (entered with
M = 0):

    8B6C-8B6F  $A0 &= ~$07C0
    8B71       A = 81:8B82()
    8B75-8B80  if A & $8000: $A0 |= A & $07C0       (slope bits 6-7, kind bits 8-10)
    8B81       RTL with A = $CA

Callers: `80:911F` (field start: player dropped from its start cell with
`A8 = 0`, `AA = $180`, `A2 = 0`, `80:9107-911D`), `81:AAE8` (actor
helper chain `81:AAE2`/`81:AAE5`, work copy = the actor slot), and the
actor handlers listed under "Callers of `81:8B82`" below. It is also the
`def+4` move routine of 22 actor definitions.

### Move with collision (`81:8B82`)

**Interface.** Entered with `JSL` (any M/X, D = 0; DB saved and set to
`$81`, restored at exit). Returns with M = 0, X = 0 and A = `$CA`.

- Reads `$A2`, `$A4`, `$A6`, `$A8`, `$AA` (the work copy: the player's
  `$0400-$040A` or an actor slot's `+$00-$0A`, docs/wram.md) and the map.
  `$A0` is not touched (the wrapper `81:8B6C` updates it).
- Writes `$A2` always (0 at each pass, final value at `8FB6`, `8FC7` or
  `8FE1`); `$A4`, `$A6` unless result bit 0 is set. **`$A8` and `$AA` are
  never written.** X and Y are clobbered.
- Direct-page scratch: `$80-$87`, `$88` (x0 being placed), `$8A` (body
  top y being placed), `$8C` (x0 at entry), `$8E` (y at entry), `$94`
  (map index of y's cell row and x's column, from `$7E:4000`), `$C0`
  (row-r column mask, then the map index of the floor cell row), `$C2`,
  `$CA` (result), `$CC` (y for the row-in-cell, or 0), `$CE` (target y).

**Pseudo-code.** Names: `x_old = $8C`, `y_old = $8E`, `y_tgt = $CE`,
`x = $88`, `y = $8A`, `row = $94`, `c = $80` (pixel column of `x`,
0-7), `CA = $CA`. `cols(i)` is `81:906F` (below, with `c` in `$80`).

    ENTRY
    8B82-8B86  REP #$30; push DB; DB = $81
    8B87       CA = 0
    8B89-8B8F  x_old = A4 − $1C0
    8B91-8B92  a = x_old + A8                        (CLC; ADC; carry dropped)
    8B94-8BB0  if a <u $7CC0:      x = a
               else if a <u $C000: x = $7CBF; CA |= $1000      (8BA8-8BAD, right edge)
               else:               x = 0;     CA |= $2000      (8B9E-8BA3, left edge)
    8BB2-8BBB  y_old = A6 − $340 − A2
    8BBD-8BC0  y_tgt = y_old + AA

    PASS (8BC2; WALL comes back here with x changed)
    8BC4-8BC6  y = y_tgt
    8BC8       A2 = 0
    8BCA-8BD3  ri = ((y + $C800) & $FE00) >> 3      ((pixel y + 32) >> 3, × 64)
    8BD4-8BE6  if ri ≥u $1100: ri = $1100 if ri <u $1900 else 0
                                                     (y ≥ 512 px → border row 64; y < −32 px → row −4)
    8BE8-8BF1  row = ri | ((x >> 9) & $3F)
    8BF5-8BFD  c = (x >> 6) & 7                      (ASL ASL XBA AND #7)
      edge probe of cell row r+1, A 8-bit (8C01 clears B first, so TAY gives Y < $100)
    8C06-8C14  b = cell(row + $40); if shape8(b) ≠ 0 and 9908[shape8(b) | c] ≠ 0 → HIT
    8C16-8C22  c2 = c + 5; i = row; if c2 & 8: c2 &= 7; i += 1      (pixel column x0 + 13)
    8C24-8C34  b = cell(i + $41); if shape8(b) ≠ 0 and 9908[shape8(b) | c2] ≠ 0 → HIT
      top cell row r
    8C36-8C3D  m = cols(row)                          ($C0)
    8C3F-8C4B  a = word 9302[(y >> 6) & 7] & m        (rows from y's own row down)
    8C4D-8C4F  if a = 0 → FLOOR
    8C52-8C58  if a <u $80: k = 0, m = a → PUSH;  else → HIT

    HIT (8C5A)
    8C5C-8C6C  m = cols(row + $40); if m ≠ 0: k = 8 → PUSH
    8C6E-8C7E  m = cols(row + $80); if m ≠ 0: k = $10 → PUSH
    8C80-8C83  v = 8 → PUSH at 8C8B

    PUSH (ceiling: put the top just below the bottom-most solid row found)
    8C85-8C88  v = k + 1 + word 91E2[m]               (SEC; ADC; all 16 bits kept)
    8C8B-8C99  y_c = (y & $FE00) + (byteswap(v) >> 2)
                 = top of cell row r + (v & $FF) px + (v >> 10)
    8C9B-8CA7  h = |x − x_old| >> 1                   ($82; difference taken as signed 16-bit)
    8CA9-8CAF  a = max_u(y, y_old)
    8CB1-8CBF  a = a + h − y_c; if (a ^ $8000) <u $7F80 → WALL   (pushed more than h + 2 px below)
    8CC2-8CC4  y = y_c
    8CC6-8CD0  row += (v & $F8) << 3                  (cell rows moved; the high byte is dropped)
    8CD2-8CD7  CA |= $4000

    FLOOR (8CD9)
    8CDB-8CE8  yc = y; if (y − $3800) ≥u $8800: yc = 0       ($CC; y outside pixels −32..511)
    8CEA-8CF2  c = (x >> 6) & 7
    8CF4-8D06  fr = row + $80;  m = cols(fr); if m ≠ 0: k = $10 → STEP     ($C0 = fr)
    8D08-8D1A  fr = row + $C0;  m = cols(fr); if m ≠ 0: k = $18 → STEP
    8D1C-8D2A  fr = row + $100; m = cols(fr); if m = 0 → DONE           (no floor)
    8D2D-8D41  m = word 90DA[(yc >> 6) & 7] & m; if m = 0 → DONE        (only rows ≤ y's row-in-cell)
    8D44       k = $20

    STEP
    8D47-8D62  d = ((k + word 90E2[m & $FF]) & $FF) − ((yc >> 6) & 7)   (px from y to the floor's top row)
    8D64-8D6C  if d >u $1B → DONE                     (no floor within the 27-px body)
    8D6F-8D7C  y_f = y − (($1B − d) << 6)             (so the floor's top row is y_f + 27)
    8D7E-8D8C  if ((y_f ^ y) & $FFC0) ≠ 0 and CA & $4000 → WALL   (step up after a ceiling push)
    8D8E-8D9A  h = |x − x_old| >> 1
    8D9C-8DA2  a = min_u(y, y_old)
    8DA4-8DB0  a = a − h − y_f; if (a ^ $8000) ≥u $80C0 → WALL     (raised by h + 3 px or more)
    8DCD-8DCF  y = y_f

      floor cells and kind (8DD1-8E77)
    8DD1-8DE2  t = y + $C6C0                          ((pixel y + 27) × 64, unbiased)
               if t ≥u $8000: t = 0 if t & $4000 else $7FC0
    8DE5-8DF6  j = (((x & $7E00) >> 8) | ((t & $7E00) >> 2)) >> 1      (row × 64 + column)
    8DF7-8E01  bL = cellF(j), bM = cellF(j+1), bR = cellF(j+2)          ($80, $81, $82; word loads)
    8E03-8E0A  fy = (t >> 6) & 7                      ($84)
    8E0C-8E17  X = c; $85 = $86 = $87 = 0
    A 8-bit:
    8E1B-8E33  kmax = 0; if shape8(bL) ≠ 0 and 99C8[shape8(bL) | fy] & 8DB5[c] ≠ 0:
                   $85 = shape8(bL) | fy; kmax = bL & 7
    8E35-8E51  if shape8(bM) ≠ 0 and 99C8[shape8(bM) | fy] & 8DBD[c] ≠ 0:
                   $86 = shape8(bM) | fy; if (bM & 7) ≥u kmax: kmax = bM & 7
    8E53-8E6F  if shape8(bR) ≠ 0 and 99C8[shape8(bR) | fy] & 8DC5[c] ≠ 0:
                   $87 = shape8(bR) | fy; if (bR & 7) ≥u kmax: kmax = bR & 7
    8E71-8E77  CA |= ($80 | kmax) << 8                (bit 15 and kind, OR'ed into what CA holds)

      slope bits (low byte of CA, A 8-bit)
    8E7B-8E7E  CA &= ~$00C0
    8E8E-8E9F  if c ≥u 2: CA |= 92E2[$86 >> 3] & $60       ┐ left half (pixels x0..x0+6):
    8EA1-8EAE  CA |= 92E2[$85 >> 3] & $60                  ┘ bit 6 = shape 18/19, bit 5 = other solid
    8EB0-8EBD  q = c + 7; if q & 8: ($85, $86) = ($86, $87) (16-bit LDY/STY); q &= 7
    8EBF-8ED0  if q ≥u 2: CA |= 92E2[$86 >> 3] & $90       ┐ right half (x0+7..x0+13):
    8ED2-8EDF  CA |= 92E2[$85 >> 3] & $90                  ┘ bit 7 = shape 16/17, bit 4 = other solid
    8EE1-8EE9  CA &= ~((((CA & $FF) << 2) & $C0) | $30)    (bit 5 clears 7, bit 4 clears 6; 4, 5 cleared)

      head re-check at the new y
    8EED-8F04  i = (((y − $3800) & $FE00) >> 3) | ((x >> 9) & $3F)    (no clamp here)
    8F05-8F29  m = cols(i); if m ≠ 0 and word 9302[(y >> 6) & 7] & m ≠ 0 → WALL

      foot offset A2 (8F2C-8FC9)
    8F38-8F3F  if CA & $C0 = 0 → DONE                (A2 = 0)
    8F42-8F47  if CA & $C0 = $C0: CA &= ~$C0 → DONE  (8FCB; A2 = 0)
    8F4A-8F65  i = fr ($C0); q = c + 7; if q ≥u 8: i += 1; q &= 7     (centre column = A4's pixel)
               (8F4C-8F53: ASL XBA AND #2 of $40 or $80 is always 0, so LDA #1 at 8F53 never runs)
    8F67-8F7A  m = word 9908[shape8(cell(i)) | q] & $FF; dy0 = 0
    8F7C-8F8E  if m = 0: m = word 9908[shape8(cell(i + $40)) | q] & $FF; dy0 = 8
                         if m = 0: A2 = $80 → DONE (8FC4-8FC9)
    8F91-8F9E  fr7 = ((y >> 6) + $1B) & 7             (contact row inside its cell)
    8FA0-8FA9  e = ((dy0 + word 90E2[m]) & $FF) − fr7  (centre floor depth below the contact row)
    8FAB-8FB0  if e ≥u 3: e = 3                        (a negative e also becomes 3)
    8FB3-8FB6  A2 = e << 6
    8FB8-8FC2  if A2 <u $80: CA &= ~$C0

    DONE (8FD0)
    8FD4-8FD7  if CA & 1 → EXIT                       (nothing written except A2 = 0 from 8BC8)
    8FD9-8FE1  if CA & $8000 = 0: A2 = $40
    8FE3-8FE9  A4 = x + $1C0
    8FEB-8FF4  A6 = y + $340 + A2
    EXIT 8FF6-8FF9  restore DB; A = CA; RTL

    WALL (9004)
    9006       n = 0
    9009-9015  L = ((x − $C0) & $FE00) | $BF          ($80: body's right edge at the end of a cell)
    9017-9022  if L <u $8000 and L + $80 ≥u x_old: n += 2     (BMI on the ORA result)
    9023-902C  R = (x + $200) & $FE00                 ($82: body's left edge at a cell start)
    902E-903B  if R <u $7C80 and R − $81 <u x_old: n += 1
    903C-903F  if n = 0: CA |= 1 → DONE               (8FFA-9001)
    9041-9048  if n = 3 and A8 < 0 → right            (never true, see below)
    904A-904B  if n = 1 → right
    904D-905B  left:  CA = (CA & $0FFC) | $1000; x = L → PASS
    905E-906C  right: CA = (CA & $0FFC) | $2000; x = R → PASS

(For "never true" at `9041-9048` and the other details a bit-exact port
needs, see "Quirks of `81:8B82`" below.)

**`81:906F`** — `cols(i)`, `c` in `$80` (0-7): OR of the `81:9908`
column masks of the body's 14 pixel columns in the cell row at `i`
(`$7E:4000 + i`), A = 8-bit mask (bit n = pixel row n). X is not
preserved (`90BA`), Y clobbered; `$82` used.

    906F-9076  s = cell(i) & $F8; acc = 0
    9078-908E  if s ≠ 0: for j = 0 .. 3 − (c >> 1): acc |= word 9908[(s | c) + 2j]
                         (Y = (c >> 1) | $FFFC counts up to 0)
    908F       $82 = acc
    9091-90AF  if c ≥u 3: i += 1; s = cell(i) & $F8
                          if s ≠ 0: $82 |= word 9908[s] | word 990A[s] | word 990C[s] | word 990E[s]
    90B1-90B8  s = cell(i + 1) & $F8; if s = 0: return $82 & $FF       (90D4-90D9)
    90BA-90D3  n = ((c + 5) >> 1) & 3; acc = $82
               for j = 0 .. n: acc |= word 9908[s + 2j]                (DEY/BPL: n + 1 reads)
               return acc & $FF

The low byte collects columns `c, c+2, …` of the first cell, the even
columns of the middle cell (when `c ≥ 3`) and columns `0, 2, …, 2n` of
the last cell; the high bytes (odd columns, and one byte past a shape) are
dropped. Because `81:9908`'s columns come in equal pairs this equals the OR
over exactly the columns `x0 .. x0+13`; the literal form above is exact in
any case.

**Result `$CA`** (A on return):

| Bit | Set at | Meaning |
|-----|--------|---------|
| 15 | `8E71-8E77` | a floor was found in the final pass (the body stands on it: floor top row = `y + 27`) |
| 14 | `8CD2-8CD7` | the final pass pushed the body down below a ceiling |
| 13 | `8B9E-8BA1`, `905E-9066` | x clamped at the left edge, or pushed right out of a wall (wall on the left) |
| 12 | `8BA8-8BAB`, `904D-9055` | x clamped at the right edge, or pushed left (wall on the right) |
| 8-10 | `8E71` | kind (cell bits 0-2): the largest kind among the floor cells touching the body at the floor row, OR'ed over passes (quirk 2 below) |
| 7 | `8EBF-8EE9`, `8FB8` | floor rising to the right (shape 16/17) among the floor cells of the right half (pixels `x0+7..x0+13`), no cell of shape 1-15 or 20-23 among those of the left half (`x0..x0+6`), bit 6 not also set, and the centre floor at least 2 px below the contact row (or no solid in the centre column in two cell rows) |
| 6 | `8E8E-8EE9`, `8FB8` | mirror image: shape 18/19 (floor rising to the left) in the left half, no shape 1-15 or 20-23 in the right half |
| 4, 5 | `8E8E-8EDF` | working bits, always cleared at `8EE9` |
| 0 | `8FFA-8FFF` | no wall snap within 2 px: `A4`/`A6` not written, `A2 = 0` |
| 1-3, 11 | — | never set |

With bit 0 the other bits are whatever the last pass left.

**`$A2` on return**:

| Case | `$A2` | Where |
|------|-------|-------|
| no floor (bit 15 clear) | `$40` | `8FDE-8FE1` |
| floor, no slope bit or both | 0 | `8BC8` |
| floor, one slope bit, centre column empty in the floor cell row and the one below | `$80` | `8FC4-8FC7` |
| floor, one slope bit, centre floor `e` px below the contact row | `min(e, 3) << 6` (`e < 2` also clears the slope bits) | `8FB3-8FC2` |
| bit 0 | 0 | `8BC8` |

`A6 = y + $340 + A2`, and the next call subtracts the same `A2`
(`8BB9`), so `A2` moves only the reported `A6` (the sprite's feet on a
slope), not the body.

**Behaviour in words.** The target `x0` is clamped to the field. The body
is placed with its top at the target `y`; if its top cell rows overlap
solid pixels (the edge columns of cell row r+1, or rows from `y` down in
cell row r) it is pushed down below them, at most `|dx|/2 + 2 px` beyond
the lower of the target and old top. Then the first non-empty cell row
among r+2, r+3, r+4 under the 14 columns gives the floor; if its top row
is at most 27 px below `y` the body is raised onto it, at most
`|dx|/2 + 3 px` (exclusive) above the higher of the target and old top,
and not at all after a ceiling push. A failed limit or a solid head row
after the step is a wall: the body is snapped left or right to a cell
boundary if that is within 2 px of its old `x0`, and the vertical part runs
again from the target `y`; otherwise nothing moves (bit 0).

### Collision tables (bank `$81`)

In addition to `81:99C8`, `81:9908`, `81:8850`, `81:9302`, `81:92E2`
(Shape tables under "Map" above):

| Table | Size | Index | Value | Read by |
|-------|------|-------|-------|---------|
| `81:89A8` | 8 | pixel column `c` | `$FF >> c` (left cell, columns `c..7`) | `81:8973` |
| `81:89B0` | 8 | `c` | `FC FE FF FF FF FF FF FF` (middle cell) | `81:8988` |
| `81:89B8` | 8 | `c` | `00 00 00 80 C0 E0 F0 F8` (right cell) | `81:899C` |
| `81:8B4C` | 32 | `4·r`, `r` = pixel row in cell | per `r`: `[r·4] = (1 << max(r−4,0)) − 1`, `[r·4+1] = (1 << min(r+4,8)) − 1`, `[r·4+2] = ($FF << r) & $FF`, `[r·4+3] = 0` | `81:8A0A-8A12` |
| `81:8DB5` | 8 | `c` | same bytes as `81:89A8` | `81:8E27` |
| `81:8DBD` | 8 | `c` | same bytes as `81:89B0` | `81:8E41` |
| `81:8DC5` | 8 | `c` | `00 00 00 80 C0 E0 F0 1F` — index 7 is `$1F`, where `81:89BF` has `$F8` | `81:8E5F` |
| `81:90DA` | 8 | `r` | `(2 << r) − 1` (`01 03 … FF`) | `81:8D3A` (word read) |
| `81:90E2` | 256 | byte `v` | index of the lowest set bit (= topmost solid row of a column mask); `v = 0` → 8 | `81:8D59`, `81:8FA2` (word reads, then `AND #$FF`) |
| `81:91E2` | 256 | byte `v` | index of the highest set bit (= bottom-most solid row); `v = 0` → 8 | `81:8C88` (word read, high byte kept, see PUSH) |

`81:92E2` has 32 entries: `$00` for shape 0, `$30` for 1-15 and 20-31,
`$90` for 16-17, `$60` for 18-19. `81:9302` is 8 bytes followed by code
(`81:930A`); it is always read as a word and ANDed with a byte, so the high
byte never matters. `81:8850-8857`, `81:89A8-89BF`, `81:8B4C-8B6B`,
`81:8DB5-8DCC` and `81:90DA-9309` (`90DA`, `90E2`, `91E2`, `92E2`,
`9302`) sit in the listing's "gap" blocks after `81:884F`, `81:89A7`,
`81:8B49`, `81:8DB2` and `81:90D9`.

Properties of `81:9908` that the code relies on (checked on all 24 shapes):
the columns come in equal pairs (`9908[8s+2k] = 9908[8s+2k+1]`), and within
a shape the column masks form a chain (each column's mask contains, or is
contained in, the next one's: 16, 17, 20, 21 grow to the right; 18, 19, 22,
23 shrink). Shapes in the field maps are 0-9, 13, 16-23 (docs/fields.md),
so the tables are never indexed past shape 23 by map data.

### Callers of `81:8B82`

From `lst.py callers 81:8B82`; return addresses counted in the logged demo
run (see "Collision verification" below):

| Call | Routine | Work copy before the call | Use of the result |
|------|---------|---------------------------|-------------------|
| `80:9411` | ladder (`80:9403-9420`) | player copy with `AA = $40`; `A4`, `A6`, `AA` pushed | `A4`, `A6`, `AA` pulled back, `A2 = 0`; bits tested from `80:9420` |
| `80:966E` | ledge climb (`80:9666-967C`) | `A4 = X`, `A6 = Y`, `A8 = AA = 0` | bit 0 → `80:917E`; then `A8 = AA = 0` |
| `80:9700` | `80:96FA` | player copy; `A4`, `A6` pushed | bit 0 → `80:9725`; else old position + velocity compared with the new `A4`/`A6` (`80:970B-971F`) |
| `80:9BB3` | player common tail (§3) | player copy, `vx`, `vy` clamped to ±`$180` | §3 "Common tail" steps 4-9 |
| `80:AB6C` | death fall `80:AB26` | player copy after gravity | `80:AB70-AB80` |
| `81:8B71` | `81:8B6C` (above) | — | — |
| `81:CE71` | actor placement `81:CE49-CE86` | `A4 = $80`, `A6 = $82 − $500` (from `81:CD23`, also stored to the slot's `+4/+6`), `A2 = A8 = 0`, `AA = $180`, after `81:89C0` returned 0 | bit 15: slot `+2/+4/+6 = A2/A4/A6` |
| `81:AEF3` | `81:AEEB`, handler of actor type `$12` (definition `81:D638`; field `$29`, slot 2, two spawn cells) | the actor's work copy (`81:9AC3`) after gravity `81:9F90` (`AA += $12`, at most `$180`) and the floor drift `81:9F12` | bit 0 → `81:A0A7`; the rest from `81:AEFC` |
| `81:ACDB`, `81:AD50` | `81:AC2B`, handler of actor type `$0C` (definition `81:D5A2`) | actor work copy | no record puts type `$0C` in a slot and its definition word appears nowhere else in banks `$80-$82`: not reachable |
| `82:8B61` | stuck test `82:8B3B` of the float platforms and the switch gate (§4 "Float platforms") | `A4/A6/A2 = $0404/$0406/$0402`, `A8 = AA = A0 = 0` | C = result bit 0 |

Every direct call in the full listing (`tools/dis65816.py` with every
`tools/um_entries*.txt`) is above. Indirectly, `81:8B6C` (which calls
`81:8B82` at `81:8B71`) is the `def+4` move routine of 22 actor
definitions, called through `JSR ($0004,X)` at `81:9C8B`, `81:9E58`,
`81:9FF8`, `81:A090`; no pointer of `tools/um_entries_ptrs.txt` leads to
either routine. Each site was
traced back to its entries by tracing every entry of
`tools/um_entries_static.txt`, `tools/um_entries_ptrs.txt`, the other
entry files and the reset vector alone (`tools/physcheck/reach.py` on
`tools/dis65816.py`'s tracer); the field use of each actor type is from
the records' bytes `$06-$0B` and the spawn cells of the 49 maps.

Callers of `81:8B6C`, besides `80:911F` and `81:AAE8` (§4 "Pixel
queries"):

| Call | Routine | Before the call | Use of the result |
|------|---------|-----------------|-------------------|
| `81:B182`, `81:B197`, `81:B235`, `81:B24E` | the shared body of `81:B018`/`81:B021`/`81:B030`, handlers of types `$22`, `$13`, `$14` (definitions `81:D782`, `81:D656`, `81:D674`; `$13` in fields `$07`, `$28`, `$2A` and `$14` in field `$07`, with spawn cells; `$22` in no record) | actor work copy; gravity `81:9F90` (`81:B17C` with `81:9F12`, `81:B232`), or `81:9FA6` (`A8 += $12` with `$A0` bit 0 set, `−$12` clear, kept within ±`$100`; `81:B191` with `81:B26A`, `81:B24B`) | bit 0 → `81:B267` at all four; the other bits pick the next state (`81:B18E`, `81:B1A3-B1AA`, `81:B23E-B247`, `81:B257-B25F`) |
| `81:B8FE` | `81:B849`, type `$30` (fields `$08`, `$3B`) | actor work copy, gravity, `A6 += $480` for the call and `−= $480` after (the body tested 18 px lower) | landing `81:9FFB` |
| `81:B4F4` | `81:B4F1`, reached only through the parameter blocks `81:B3FD`/`81:B409` that `81:B42F` (type `$1D`, definition `81:D710`) selects | actor work copy after `81:9FA6` | type `$1D` is in no record: not reachable |

### Collision verification

**Listing.** `build/um.lst` decodes `81:8800-8B81` and `81:8B82-90D9`
without overlapping decodes; the 8-bit sections are `81:8C06-8C34`,
`81:8E1B-8E77`, `81:8E8E-8EE9` (M = 1, X = 0), the same widths the census
ran them with (`tools/um_widths.txt`: `018C06-018C36 10`,
`018E1B-018E79 10`, `018E8E-018EEB 10`, the rest `00`). The `TAY`s in the
8-bit sections copy the whole 16-bit accumulator; B is 0 there because
the last 16-bit value before each `SEP #$20` has a zero high byte
(`LDA #$0000` at `8C01`, `8A25`, `8A8D`, `8AF1`; `AND #$0007` at `8E11`
and `8E87`). Not executed in the census: `81:8924` (all),
`8BDE-8BE1`, `8DDA-8DE2`, `8F17-8F29`, `8F47`, `8F53`, `8FC4-8FCE`,
`8FFA-9001`, `9046-9048`, `89DB-89E5` and `8B49` of `81:89C0`, and the
Y-clamp branches of `81:8800-88E3`.
`81:90DA-9A87` is reported as one gap: it holds the tables above and,
from `81:930A`, executed code the tracer did not reach (`81:930A` is a
second wrapper like `81:8B6C` around a different mover `81:9324`, which
keeps its result in `$DE`; "Second mover" below).

**Verified** (Mesen; output in `ref/re-physics/collision/`):

- Attract demos from power-on, no input, 12000 frames (4 demo
  segments; `mesen/collision_log_probe.lua --define STOP_FRAME=12000`):
  every call of `81:8B82` logged with its inputs, a map window
  of 18 × 10 cells and its outputs. A Python transcription of the
  pseudo-code above (`tools/physcheck/collision_model.py`, replayed by
  `tools/physcheck/collision_verify.py`) reproduces `$CA`, `$A2`, `$A4`, `$A6` and the number
  of passes on **12520 of 12520** calls (return addresses `81:8B74`
  10288, `80:9BB6` 2112, `80:9703` 116, `80:9414` 4); `$A8`/`$AA` were
  unchanged on every call. `81:89C0` 160 of 160 (148 blocked), `81:8800`
  2860, `81:8858` 3000, `81:88A6` 16, `81:88CF` 3000 of the same counts
  (A, X and Y on return). `81:8924` was not called.
- Randomised calls (`mesen/collision_fuzz_probe.lua`, replayed with
  `collision_verify.py <ref> fuzz_8b82.txt`): from frame 2600 every call of `81:8B82` was given
  random `A2/A4/A6/A8/AA` (|velocity| ≤ `$180`) and a random 18 × 10-cell
  map window (restored afterwards); 14000 calls, 13911 replayable (89 read
  outside the logged window), **13911 equal**. They cover the edge
  clamps, the ceiling push from cell rows r, r+1, r+2 including the
  sub-pixel carry of quirk 1 below, all three WALL entries of the vertical part
  (`8CBF`, `8D8C`, `8DB0`) and the head re-check (`8F29`), both wall
  snaps, bit 0, the `81:90DA` filter and the empty centre column. Not
  reached: both slope bits (`8F47`), the `t` clamp (`8DDA-8DE2`).
- `$7F:4000-413F` read 0 at every 1000th frame of the demo run
  (`coll_7f.txt`).
- Re-run from the repository (`ref/re-physics3/collision/`, 3000 frames
  and 500 randomised calls): 3130 of 3130 `81:8B82` calls, `81:89C0` 40 of
  40, the four pixel queries all equal; 498 of 498 replayable randomised
  calls equal.

### Quirks of `81:8B82` (for a bit-exact port)

1. **Sub-pixel in the ceiling push** (`8C85-8C99`): the word read of
   `81:91E2[m]` brings `81:91E2[m+1]` into the high byte, and the
   `XBA`/`LSR LSR` moves its top bits into the result: `y_c` gets `+1`
   (one 1/64 px) when `81:91E2[m+1] ≥ 4`, i.e. for `15 ≤ m ≤ $FE`
   (`m = $FF` reads `81:92E2[0] = 0`). For `m ≤ 14` or the `v = 8` path
   the sub-pixel is 0.
2. **Kind bits accumulate**: `WALL` keeps `CA` bits 2-11 (`AND #$0FFC`),
   so a pass that reached `8E71` and then failed the head re-check
   (`8F29`) leaves its kind (bits 8-10) and slope bits (6-7) in `CA`. The
   next pass ORs its own kind in (`8E71`) and clears only 6-7 (`8E7E`);
   if it finds no floor, bits 6-10 stay set with bit 15 clear. Callers use
   bits 6-10 only together with bit 15 (`80:9BD2`, `81:8B75`).
3. `81:8DC5[7] = $1F`: with `c = 7` the right floor cell is tested at its
   columns 3-7 (pixels `x0+12 .. x0+16`) instead of 0-4.
4. `n = 3` is impossible: both candidates need `L ≥ x_old − $80` and
   `R ≤ x_old + $80`, but `R − L` is `$141` (`x & $1FF ≥ $C0`) or `$341`;
   with `x_old` wrapped (`A4 < $1C0`) the left test cannot pass
   (`L <u $8000`). So `9046-9048` never run (also absent from the census).
   With `|A8| ≤ $180` a second `WALL` in the same call always ends in
   bit 0: after `x = L` the next `L` is `$200` lower and the next `R` is
   `≥ x_old + $C0`; after `x = R` likewise.
5. `cols()` (`81:906F`) reads one byte past the cell row when `c ≥ 3`
   (cells `i`, `i+1`, `i+2`), so at column 62/63 it reads the next row's
   first cells; the port must index the map linearly as the original does.
6. Out of the map's rows (body top `y` below pixel 511 or above −32; the
   player can be there between leaving the field and `80:9170`):
   `8BD4-8BE3` clamps `row` to border row 64 (`$7E:5100`) or −4
   (`$7E:4000`) and `8CE8` sets `yc = 0`. Below the field the floor search
   then reads rows 66, 67 (border copies of row 63) and, as "row 68",
   `$7E:5200-$7E:523F` (the CGRAM shadow); a hit there gives `d = 32 +
   ctz ≥ 32` and is rejected, so those bytes never make a floor. But if
   the clamped rows give a floor (rows 66/67 below, the border rows −2/−1
   above, when the field's edge row is solid under the body), the head
   re-check `8EED-8F29` uses the unclamped `y` and reads
   `$7E:4000 + (((y − $3800) & $FE00) >> 3) + col` — somewhere in
   `$7E:5100-$7E:6001` for such `y` — and the centre probe may read
   `$7E:5200-$7E:523F`. A port must give those reads the same WRAM bytes
   (or record the case as a difference).
7. All `81:9302`, `81:90DA`, `81:90E2`, `81:9908` word reads are masked to
   their low byte before use; only `81:91E2` (quirk 1) keeps its high byte.

### Second mover (`81:9324`)

Actors only. The wrapper `81:930A` is the `def+4` move routine of actor
types 3, 6, 7, `$21`, `$2F` (definitions `81:D494`, `81:D4EE`, `81:D50C`,
`81:D764`, `81:D7BE`); direct calls are `81:A706`, `81:A743`, `81:A75D`
(handler `81:A6F3` of types 7 and `$21`: bit 0 → `81:A0A7`, bits 12-15
pick its next direction, `81:A70A-A733`, `81:A761-A783`) and `81:CEE9`
(spawn placement `81:CEC1`, docs/fields.md). The body is a 12 × 12 px box
whose top-left pixel is 6 px left of and above the point `$A4`/`$A6`. It
neither reads nor writes `$A2`.

**Box test `81:950E`** (also entered at `81:94FC`, which sets `$CC = A4 −
$180`, `$CE = A6 − $4180`). In: `$CC` = box left x, `$CE` = box top y
(10.6, Y unbiased). Out: A = OR of the row masks, Z set when free,
returned with M = X = 1; `$E0..` one byte per cell row (bit n = pixel row
n of that cell row is solid in some column of the box), `$89` = number of
cell rows, `$8A` = r.

    950E-9512  push DB; DB = $81
    9513-9535  $D0 = $CE; a = $CE & $FE00
               a <u $8000: ro = (a >> 3) + $100      ($7E:4000 + ro = the cell row)
               else: ro = $1100 (row 64) if bit 14 of a is clear (y ≥ 512 px),
                     0 (row −4, $7E:4000) if set (y < 0); $D0 = 0
    9537-953E  $CC ≥u $7D40 → OFF                      (box from pixel 501 on, or x < 0)
    9541-9551  [$80] = $7E:(4000 + ro + ($CC >> 9))   (24-bit pointer, $82 = $7E)
    9553-9568  c = ($CC >> 6) & 7 ($84); r = ($D0 >> 6) & 7 ($8A)
    956B-9594  m_first = 9626[r] = $FF << r; m_last = 962E[(r + 3) & 7] = (2 << ((r + 3) & 7)) − 1;
               cell rows = 2 + ((r + 3) >> 3)          (12 pixel rows from r)
    per cell row k (9598-9617):
      v = OR of 9908[shape8(cell) | col] for col = c & 6, +2, …: 6 entries, 7 when c is
          odd, running on into the next cells (an empty cell counts as 4 entries)   9598-95F3
      $E0[k] = v & (first row: m_first; last row: m_last; else $FF)                   95F6-9617
      next row: the row's start low byte + $40, carry into $81 (9606-9613);
      next cell in the row: INC $80 (8-bit, no carry; 95BB, 95EB)
    9619-9625  $E0[rows] = 0; A = OR of $E0[0 .. rows−1]

`81:9576-9584` never runs: `ADC #3` on r ≤ 7 never sets N for the `BPL`
at `81:9574` (the same at `81:94D2`). Because the columns of `81:9908` come
in equal pairs, the 6 (or 7) entries cover exactly the pixel columns
`c..c+11`. The 8-bit `INC $80` would wrap inside a 256-byte page, but the
box never reaches past column 63 (`$CC <u $7D40`).

OFF (`81:94BB-94FB`): the `SEP #$30` comes before `LDA $CE`, so the row is
taken from the high byte of `$CC` still in B (`XBA`): `r' = ($CC >> 8) &
7` (`$8A`), `$E0 = 9626[r']`; with `t = r' + 3`, `$E1 = 962E[t]` (t < 8)
or `$E1 = $FF`, `$E2 = 962E[t − 8]`; `$89 = (t >> 3) + 1`; no terminator;
A = `$FF` (blocked).

**Mover `81:9324`** (in `$A4`/`$A6`/`$A8`/`$AA`; out A = `$DE`, 16-bit;
`$A4`/`$A6` written on every exit; `$A8`/`$AA` not written):

    9324-9329  push DB; DB = $81; $DE = 0
    932B-9336  $C8 = A4 + A8; $CC = $C8 − $180        (x; box left)
    9338-9343  $DA = A6 + AA; $DC = $DA − $4180       (target y; its box top)
    RETRY (9345): $CA = $DA; $CE = $DC
    TEST (934D):  box free → DONE
    DONE (9353):  A4 = $C8; A6 = $CA; restore DB; return $DE
    blocked (9366, 8-bit A/X):
      $DE & $C000 (a push was already made) → WALL      9366-936C → 9361
      X = max($89 − 2, 0); m = $E0[X], or $E0[X+1] if 0 9376-937D
      up = 12 − (8X + 90E2[m] − r); $FF when both are 0 937F-9391 ($81)
      dn = 8 + 91E2[$E1] − r if $E1 ≠ 0, else 91E2[$E0] − r if $E0 ≠ 0, else $FF
                                                        9393-93A7 ($80)
      dn <u up → CEIL, else FLOOR                       93A9-93AB
    FLOOR (93AD, 16-bit): P = up << 6
      y' = ($CA − P) | $3F;  x = y' − A6 + $40          93AF-93C5
      (|A8| ^ $8000) <u ((x ^ $3FFF) + 1) << 1 → WALL   93C8-93DC
      $CE = ($CE − P) | $3F; $CA = y'; $DE = ($DE & $3FFF) | $8000 → TEST    93DE-9400
    CEIL (9403): P = ((dn + 1) & $FF) << 6
      y' = ($CA + P) & $FFC0
      (|A8| ^ $8000) <u ((y' − A6 − $40) << 1) ^ $8000 → WALL    9405-9430
      $CE = ($CE + P) & $FFC0; $CA = y'; $DE = ($DE & $3FFF) | $4000 → TEST  9432-9450
    WALL (945D):
      A8 < 0:  $CC' = ($CC & $FE00) + $200; $C8 += $CC' − $CC; $CC = $CC'
               $C8 − 1 ≥u A4 → BIT0; else $DE = ($DE & $0FFF) | $2000 → RETRY    945D-9489
      A8 ≥ 0:  $CC' = (($CC + $2C0) & $FE00) − 1 − $2C0; $C8 += $CC' − $CC; $CC = $CC'
               $C8 <u A4 → BIT0; else $DE = ($DE & $0FFF) | $1000 → RETRY        948C-94B8
    BIT0 (9453): $DE |= 1 → DONE

In words: the box is placed at the target. If it is blocked, the topmost
solid pixel in its two lowest cell rows gives the push up (`up`) that puts
the box's bottom row above it, and the bottom-most solid pixel in its two
top cell rows the push down (`dn + 1`) that puts its top row below it; the
smaller wins (`dn <u up`). A push is refused (WALL) when it puts the box
more than `|A8|/2 + 1` px from the old y: up, `|A8| < 2·(A6 − y') − $80`;
down, `|A8| < 2·(y' − A6 − $40)` (signed; exact for differences under
`$4000`). One push per x: still blocked after it → WALL. WALL moves the box
to the cell edge it met (left edge to the next boundary to the right when
moving left; right edge to the last pixel before its cell when moving
right or standing) and retries from the target y. Each WALL moves x the
same way, so the loop ends: once the snapped x passes the old x it stops
with bit 0 and **still writes** `A4` = the snapped x and `A6 = $CA` (the
last placement's y, a push included).

**Result `$DE`**: 15 pushed up (floor), 14 pushed down (ceiling), 13 wall
while moving left, 12 wall while moving right or standing, 0 stopped (with
whatever else the last attempt left); 0 = free at the target. The next
WALL clears 12-15 (`AND #$0FFF`), the next push 14-15 (`AND #$3FFF`).
Bits 1-11 are never set.

**Wrapper `81:930A`**: `$A0 &= ~$07C0`; A = `81:9324()`; with bit 15, `$A0
|= 81:9636() & $07C0`; returns the mover's result (`81:930A-9323`).
`81:9636` reads the pixel row 6 px below the point (`y = A6 − $3E80`, `x0
= A4 − $180`, each clamped: negative → 0, 512 px or more → `$7FC0`,
`81:963B-9669`) across the 12 columns of the box (first cell `96FA[c] =
$FF >> c`, then `9702[min(n, 8)]`, the n leftmost columns for the n
columns left, `81:9687-96BD`). For each cell whose pixels there are solid
(`99C8[shape8 | row]`) it ORs `81:970B[shape]` (`$80` for shapes 16 and
17, `$40` for 18 and 19, else 0) and keeps the largest kind; A = `kind <<
8 | those bits` (`81:96A5-96F9`). Unlike `81:8B82` both slope bits can be
set at once, and there is no foot offset.

## 5. Fishing line

### Objects

**Line state** `$0600-$0631`:

| Addr | Size | Meaning | Evidence |
|------|------|---------|----------|
| `$0600` | 2 | offset of the last corner node: `$10 × n` (`$10..$E0`: the insert refuses at `$E0`, so n ≤ 14; corners are nodes 2..n, so at most 13 corners; with `$0600 = $E0` the player node n+1 is node 15 at `$05F0`) | `80:CBC9-CBD5`, `80:C86A-C874`, `80:BF88` |
| `$0602` | 2 | line length, px (sum of segment lengths) | `80:CAD5` |
| `$0604` | 2 | rest length, biased `$8000` | `80:BF7C`, `80:C5E7` |
| `$0606` | 1 | reel input repeat state | `80:C54C-C586` |
| `$0608` | 2 | line flags (below) | |
| `$060A` | 2 | diagonal flight fraction | `80:C28A` |
| `$060C` | 2 | hooked actor slot address (bit 15 = special object) | `80:C30E`, `80:C4FC` |
| `$060E` | 2 | pull scale when hooked to an actor: 0 at the cast (`80:BF91`), `$0800` on every frame a hooked actor runs its hooked branch with `$0614 = 0` (`81:9D9C-9D9F`); no other writer in the listing. `$0800` makes the scale step of the pull an identity, 0 halves the pull (below) | `80:A39C`, `80:BF91`, `81:9D9F` |
| `$0610`/`$0612` | 2 | lure offset from the hooked actor, clamped to its box | `80:C452-C4B0` |
| `$0614` | 2 | caught-actor timer (below): `$0200` when a hooked actor reaches the player, counts down while the actor hangs from the rod; while non-zero it blocks casting, ladders, turning and the ledge grab and changes floor acceleration | `81:9BDA`, `81:9CC7`, `81:9D1C`, `80:97D9`, `80:998D`, `80:9A24`, `80:9CCB`, `80:A510`, `80:BF01` |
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
| 10 | lure on a moving floor or a conveyor this solve: cleared at the start of every solve (`80:D396`), set by the moving-floor step (`80:D3C2`; undone at `80:D3F4` when the hook pixel is no longer solid) and by the conveyor paths (`80:D6CC`). **Nothing reads it**: the 58 instructions of the full listing that read `$0608` (bank `$80-$82`; none reads `$0609`) are read-modify-writes that keep or clear it, masks without bit 10 (`AND #$E000/$C000/$9FFF/$1000/$0007/$FFF8`, `BIT #$0001/$0080/$0200/$0800/$1000/$1900`, `BPL`/`BMI` on bit 15), the sprite copy `80:B77F` (then `& 7` and `BIT #$0800`, `80:B784`, `80:B855-B857`), and `CMP #$C000`/`#$A000` on the whole word (`80:A381`, `81:E468`, `81:E4CD`), which depend on bits 13-15 only | `80:D396`, `80:D3C2`, `80:D3F4`, `80:D6CC` |
| 9 | line cut. The segment loop met a corner in a cell whose kind has `$0470` bit 0: the cut `80:CB82` stores `$0608 = ($0608 & $9FFF) \| $0200` (`80:CBB0-CBB9`). Or the lure's turn while flying or hooked stayed blocked until the blocking cell's kind differed from the first one: same store (`80:DBB4-DBD2`). Both clear bits 13-14 too | `80:CBB0-CBB9`, `80:DBB4-DBD2` |
| 8 | lure left the map | `80:D58D` |
| 7 | line disabled (player dying / exiting) | `80:91B8`, `80:A834` |
| 2-0 | cast direction (0 = right, clockwise in 45° steps; `80:BE33`), later the lure's resting side | `80:BF33`, `80:D6CF` |

**Node array** `$0500 + $10·i`, i = 0..n+1 (n = `$0600 >> 4` ≤ 14, so
the array spans `$0500-$05FF`; when the corner maintenance removes the
last corner its tail copy also reads node n+2, `$0600-$0609` when n = 14,
`80:D9D1-D9E3`, `80:D87F-D891`):

- node 0: the lure body;
- node 1: the line's end on the lure: `node1 − node0 = 80:DC35[$0508 &
  $FC]`, entries 11.18-12.04 px long (table in "Line solver"). Which node
  moves depends on the path: flying or hooked (TURN3) and a successful
  SEARCH keep node 0 and place node 1 (`node1 = node0 + 80:DC35`,
  `80:DC21-DC28`); node 0 is moved (`80:DB0C-DB1D`: `node0 = node1 −
  80:DC35[angle]`) only on the `$0608 & $E000 = $8000` path (out,
  neither hooked nor flying), which TURN3 also takes after its cut;
- nodes 2..n: corners the line wraps around;
- node n+1: the player's hand = (`$040C` − facing bit, `$040E`), rewritten
  at the start of every solve (`80:C860-C882`).

| Offset | Meaning |
|--------|---------|
| `+0`, `+2` | X, Y px |
| `+4`, `+6` | X, Y last frame (`80:CAB1`) |
| `+8` | flags (writers and readers in "Line solver", Node flags): 15 = corner; 14 = moved this solve (cleared by the copy-back); 13 = winding side; 12 = node beside its pivot on the X axis (`80:CFD6-CFE7`, flipped by the alternate placement `80:D0E4-D0E9`); 10-8 = kind of the pivot's cell; 7 = primary placement kept (`80:D10B-D113`); 7-6 = `$C0` with bit 15 = nodes j and j+1 share one pivot (set `80:D0EB-D101` and by the split `80:C917-C91A`, skipped by the trace `80:C88E-C896`, handled as a pair by `80:D709-D8B1`); 5-4 = winding hint from a removed corner (written `80:D849-D851` / `80:D99B-D9A3`, read `80:CC20-CC32`, cleared by the copy-back `80:CAA9`/`80:CABB`); node 0's low byte = lure angle in 4-steps (`0..$FC`) |
| `+$A` | length px of the segment to node i+1 (`80:CA7B`); node 0 holds `$0C` |
| `+$C`, `+$E` | node 0: hook point; corners: pivot of the corner |

`$0602 = Σ node[i].+$A for i = 1..n` (**verified**, 345 of 346 frames; the
other, frame 2414, is a lag frame whose snapshot was taken with the CPU at
`80:CAB0`, inside the copy-back loop after the segment lengths were
written and before `$0602` is stored at `80:CAD5`; `$0250` did not advance
on the next frame).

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

**Hooked actor and catch** (actor side, `81:9C3F` for a slot with
`$18,X < 0`; `80:C446` sets `$18,X = $FFFF` on the hook). Per frame, for that
slot (X = slot, `def` = its definition pointer `$1A,X`, bank `$81`):

1. `t = $18,X − 1`; stored only while `t ≥ $FFF0` (unsigned); on reaching
   `$FFF0` `JSL 81:9D45` (sound 8 when the slot's flag bit 14 is clear and
   `def[$12] ≥ 2`) (`81:9D64-9D74`, `81:9D45-9D63`).
2. `$0614 ≠ 0` → dangle (step 5). Otherwise `$0610` and `$0612` each move
   1 toward 0 (the lure slides to the actor's centre), `$060E = $0800`, and
   the definition's hooked handler `JMP (def+$1A)` runs (`81:9D7E-9DA7`).
3. After the handler, the slot is written back (`81:9AFA-9B36`) and the
   player contact test runs only if `$0600 = $10` (no corners) and `$0614 =
   0` (`81:9B38-9B49`): overlap when `|$0C,X − $040C| ≤ $10,X + $0410` and
   `|$0E,X + $28,X − $040E| ≤ $12,X + $0412`, each tested as
   `(w + d) < 2w + 1` unsigned with `w` the half-size sum (`81:9B4E-9B86`).
4. **Catch** (overlap, slot flag bit 14 clear, `$18,X ≠ 0`; `81:9B88-9BF2`):
   `$0614 = $0200`, slot flags `|= $1000`, `$18,X = $FFF0`, `$0608 &=
   ~$8000` (the line is no longer out), sound 7. (A slot with `$18,X = 0`,
   or flag bit 14 set, takes the contact handler `JMP (def+$1C)` instead
   unless its flag bit 13 is set, `81:9B91-9B9B`.)
5. **Dangle** (`81:9C9E-9D1B`): `s = def[$0E] + 8` (16-bit); `s ≥ $10`
   unsigned → `s = 0` if bit 15 of `s` is set, else `$0F` (`ASL`, `LDA #0`,
   `SBC #0`, `AND #$0F`); step `= s + 1` (1..`$10`). `$0614 − step ≤ 0`
   (borrow or zero) → end (step 6). Else `$0614 −= step`; `a = min(($0614
   >> 4) & $FF, $20) << 4`; `(cos, sin) = 80:8F18(a)`; cos negated when
   facing left (`$0400` bit 0); the actor's `$A4 = (($0618 + 8) << 6) −
   2·cos`, `$A6 = (($061A + 8) << 6) + $4000 − 2·sin` (hangs from the rod
   tip `$0618/$061A`).
6. **End** (`81:9D1C-9D44`): `$0614 = 0`; unless `$0202` bit 8: `def[$10]
   ≥ 0` → `JSL 80:E820` (add `def[$10]`, BCD, to the score `$0257-$0259`,
   nothing during a demo, `$0204` bit 9; high score `$0254-$0256` updated;
   `80:E820-E87D`), else `JSL 80:E8F4` (`$025A += 1` BCD, capped at `$99`,
   sound `$19`, `80:E8F4-E929`) and `$0204 |= 1`. Then `$A0 = 0`: the slot
   is freed by `81:9BF7-9C1B` (clears `$0608` bits 13-14 if it is `$060C`,
   sound `$1B` when `$18,X ≠ 0`, spawn-group bookkeeping `81:9C22`, `DEC
   $026B`).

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

1. Hooked on an actor with `$060C > 0`: `m = (($060E + 8) >> 4) & $FF`,
   `p = m · (e & $FF)` (`$4202/$4203`, 8×8 unsigned, `$4216` read after two
   `NOP`s), `e = (e + ((((p << 1) & $FFFF) >> 8) & $FF)) >> 1`
   (`80:A39C-A3C1`). With `$060E = $0800` (`m = $80`) this gives `e`
   unchanged; with `$060E = 0` (the frames between the hook and the actor's
   first hooked update) it gives `e >> 1`.
2. Direction: from the player node to node n
   (`dx = node_n.x − node_{n+1}.x`, `dy = node_n.y − node_{n+1}.y`, using
   last frame's node n+1), angle `a = 80:8D00(dx, dy)`; `(sin, cos) =
   80:8F18(a)`.
3. On the floor and walking (`$A0 & 6 = 6`) with Left or Right held
   (`$F9 & 3 ≠ 0`): two `ROR`s with carry set from the `CMP #6` leave
   Right in bit 15; if Right equals the sign bit of cos (Right held and
   cos < 0, or only Left held and cos ≥ 0): `e = (e >> 2) + (e >> 3) +
   ((e >> 2) & 1)` (the last `LSR`'s carry enters the `ADC`,
   `80:A3E9-A402`).
4. `e = min(e, $1E)`.
5. `$042C = round(cos · e / 256)`, `$042E = round(sin · e / 256)` by Mode 7
   multiply (below); `vx += $042C`, `vy += $042E`.

**Verified** on every one of the 217 frames of the attract demo that run the
pull (exec callbacks at `80:A37C` for the inputs, `80:A3DB` for the angle,
`80:A3DF` for sin/cos, `80:A444` for the result; output
`ref/re-physics/main/pull.txt`): the model above, with the `81:8000` table
read from the ROM, gives `$042C/$042E` exactly, and `80:8F18` returns
`81:8000[2a]` / `81:8000[2a + $200]` on all of them. Step 1 (actor hook)
and step 3 (walking against the pull) did not occur in the demo and are
read from the code only. The 4 misses of the end-of-frame check were lag
frames: the snapshot of the previous video frame was taken with the CPU
still inside the game frame (PC `80:BD53`, `80:E2DC`, `81:CC18`,
`80:BA80` at the end of frames 2474, 2476, 2541, 2558; `$0250` not
advanced), so frames 2475, 2477, 2542, 2559 ran no player update at all.

### Line solver (`80:C84B`)

Called after every change of the lure or of the rest length. Every call
lies in the per-frame line update: `80:BFAD` (cast), `80:C071` (re-hook
at a corner), `80:C1E1` (retracting), `80:C349` (flying), `80:C378`
(release), `80:C40C` (hook), `80:C4C8` (hook on an actor), `80:C5F7`
(reel). This section transcribes `80:C829-80:E31F` and the tables just
past it (`80:E320-80:E3A8`).

**Order of one solve** (`80:C84B`):

1. **Top level** (`80:C84B-C884`): return unless the line is out; budget
   `$062E = $40`; the player node n+1 is set to the hand.
2. `JSR 80:D391`, the **lure part** (`80:D391-D6E9`): node 0 and its hook
   point on moving floors and conveyors, node 0 pushed out of a wall, the
   hook point searched for or lost. It does not return by itself: every
   path ends in `JMP 80:D6EA` (`80:D3B2`, `80:D584`, `80:D5A0`) or falls
   into it at `80:D6E9`.
3. **Corner maintenance** (`80:D6EA-DA06`): corners on moving floors,
   push-out, removal of corners whose pivot is free. It continues into
   `80:DA07` (`BCC` at `80:DA02`).
4. **Lure orientation** (`80:DA07-DC34`): node 0's angle and the placement
   of node 0 or node 1. Its `RTS` at `80:DC34`, the only `RTS` in
   `80:D6EA-DC40`, returns from the `JSR` at `80:C884` to `80:C887`.
5. **Segment loop** (`80:C887-CA94`), segment by segment from node 1 to
   the player node: trace `80:DDE9`, corner finder `80:CC20`, cut
   `80:CB82`, insert `80:CBC9`, split `80:CB06`, unwrap (`80:C976`,
   `80:CAF0`), segment length `80:8C30`.
6. **Copy-back** (`80:CA97-CAED`), `RTS`.

Two exits leave the whole line update instead: the iteration budget
running out and a failed insert, both through `80:C847` (Top level).

| Range | Contents | Part |
|-------|----------|------|
| `80:C829-C84A` | line reset, abort jump, `RTS` of the solve | Top level |
| `80:C84B-C886` | solve entry | Top level |
| `80:C887-CA94` | segment loop, remove | Segment loop |
| `80:CA97-CAED` | copy-back | Copy-back |
| `80:CAEE-CB81` | split and keep tests, jump table `80:CB4B` | Split and keep tests |
| `80:CB82-CBC8` | cut | Segment loop |
| `80:CBC9-CC1F` | insert | Segment loop |
| `80:CC20-CCA0`, `80:CF94-D115` | corner finder | Corner finder |
| `80:CCA1-CF93` | wall walks, slope stubs and slope routines | Wall walks and slope routines |
| `80:D116-D19D` | tables | Tables |
| `80:D19E-D23E` | cross product of a blocking pixel with a segment | Cross product `80:D19E` |
| `80:D23F-D2FE` | row table | Tables |
| `80:D2FF-D37C` | lure outline probe | Lure outline probe `80:D2FF` |
| `80:D37D-D390` | probe offsets | Tables |
| `80:D391-D6E9` | lure part | Lure part |
| `80:D6EA-DA06` | corner maintenance | Corner maintenance |
| `80:DA07-DC34` | lure orientation | Lure orientation |
| `80:DC35-DD34` | lure offset table | Tables |
| `80:DD35-DDE8` | cross product for the lure orientation | Cross product `80:DD35` |
| `80:DDE9-E283` | segment trace | Segment trace `80:DDE9` |
| `80:E284-E31F` | cell masks `80:E29E`, `80:E300` and their out-of-map paths | Cell masks |
| `80:E320-E3A8` | row-bit tables | Tables |

Code ranges also hold data (`80:CC99`, `80:CEFD-CF0C`, `80:CF84-CF93`,
`80:D0A7`, `80:D56C-D57B`, `80:D5A3`, `80:DE57`, `80:E0EF-E0FE`,
`80:E17A-E189`); all are under Tables.

**Conventions** (all parts):

- `N[i]` = node `$0500 + $10·i`; fields `.x` `+0`, `.y` `+2`, `.px`
  `+4`, `.py` `+6` (position at the last copy-back), `.f` `+8`, `.len`
  `+$A`, `.cx` `+$C`, `.cy` `+$E`. `n = $0600 >> 4`. Where `$90` holds
  the address `p` of node i, "`N[p+1]`" means the node at `p + $10`.
- All arithmetic is 16-bit and wraps unless a width is given ("8-bit"
  wraps mod 256). `neg(v)` = bit 15 of `v`. Compares are unsigned unless
  they say "signed" (`BPL`/`BMI` on a result, no overflow test); `<u` and
  `≥u` mark unsigned compares where it matters.
- A, X and Y are 16-bit (`REP #$30`) except where a part says otherwise:
  the wall walks run with A 8-bit, the slope routines `80:CE86`/`80:CF0D`
  return with A 8-bit, the lure orientation has three 8-bit-A stretches,
  and the segment trace runs its loops with A, X and Y 8-bit. `80:DDE9`
  can return with M = X = 1; both callers follow it with `REP #$30`
  (`80:C8AB`, `80:D322`).
- Direct page 0 (docs/wram.md: D = 0 everywhere except `80:BD28-BD69`;
  `80:DDE9` sets it again, `LDA #0; TCD` at `80:DDEB-DDEE`). Data bank
  `$80`: the line update sets it (`PHK; PLB`, `80:BEA4-BEA5`) and
  `tools/um_db.txt` records bank `$80` at `80:D6FB`, `80:DE8B`,
  `80:E110`, `80:E19D`, `80:E20F`, `80:E25A`. So absolute operands below
  `$2000` are WRAM and `$8000` and up are bank `$80` ROM (`LDA $E320,Y`
  reads `80:E320`), and `$FFF0,X` / `$FFF2,X` / `$FFF8,X` carry into bank
  `$81`, whose `$0000-$1FFF` mirrors WRAM: with X = node i they read node
  i−1's `.x`, `.y`, `.f` (`80:C959`, `80:C963`, `80:C97C`, `80:D6FB`).
- `SOLID(x, y)` = `JSL 81:8800` with X = x, Y = y: A ≠ 0 and Z clear
  (`AND #$00FF` at `81:884C`, just before `RTL`) when the pixel is solid.
  X and Y are preserved (`PHX/PHY` `81:8802-8803`, `PLY/PLX`
  `81:884A-884B`).
- `CELL(x, y)` = `JSL 81:8858`: the same test, but X and Y are **not**
  preserved. X returns the 16-bit word read at the cell (`LDA $7E4000,X`
  `81:888B`, stored over the stacked row offset `81:888F`, pulled by
  `PLX` `81:88A0`): the cell byte in the low byte (kind = `& 7`), the next
  map byte (the cell to its right) in the high byte. Y returns `(y' +
  $20) & 7` with `y'` the clamped Y (`81:886B-8873`, `PLY` `81:88A1`).
  Every caller reloads Y; the high byte of X matters once (`80:D53B`).
- `81:88A6` (X, Y = pixel): A = the cell byte from `$7E:4100`, row
  clamped to 0..63 (`81:88A9-88B5`), column `(X & $1F8) >> 3`.
- Call sites of the routines outside the solver: `SOLID` at `80:D343`,
  `80:D368` (`80:D2FF`), `80:D468`, `80:D4C1`, `80:D4E7`, `80:D554`,
  `80:D603`, `80:D613`, `80:D64B` (lure part), `80:DA4B`, `80:DACC`
  (NODE1_OUT); `CELL` at `80:D3EB`, `80:D425`, `80:D474`, `80:D4A5`,
  `80:D4B2`, `80:D4D8`, `80:D675` (lure part), `80:D79F`, `80:D7AC`,
  `80:D813`, `80:D90E`, `80:D965` (corner maintenance); `81:88A6` at
  `80:DB7B`, `80:DBB9` (TURN3); `80:8C30` (X = dx, Y = dy → A = length,
  Math routines) at `80:CA7B`; `80:8D00` (X = dx, Y = dy → 10-bit angle;
  it also writes `$80`, `80:8D02-8D07`) at `80:DB33`.
- `k0 = $0509 & 7`, node 0's kind (flag bits 10-8 of node 0, read with a
  16-bit `LDA $0509` and `AND #$0007`). `v(k) = $0440[2k]`, the signed
  vertical motion in px per frame of kind k (§4 "Kind tables").
- `MAP[o]` = byte `$7E:4000 + o`. A **cell offset** `o = $100 + row·64 +
  col` addresses `$7E:4100 + row·64 + col`; rows −4..−1 are the edge
  copies at `$7E:4000-40FF`, rows 64..67 those at `$7E:5100-51FF`
  (`80:B15B`). Cell byte = `shape << 3 | kind`.
- `ROWS[s·8 + r]` = `80:D23F[s·8 + r]`: solid pixels of row r of shape s,
  bit 7 = column 0 (a copy of `81:99C8` for shapes 0-23, Tables).
  `mask(cell, col)` = `81:9908[(cell & $F8) + col]`: solid pixels of one
  column, bit n = row n (§4).
- "Census" means the 24000-frame execution census
  `ref/census-24k/exec_mx.txt` (Census coverage and checks).

#### Top level (`80:C829-C886`)

`80:C829` — line reset, called once from field setup (`80:871B`):

    $0604 = $8000; $0602 = 0; $0600 = $0010        ; 80:C829-C837
    for X = $05EE down to $0500 step 2: [X] = 0    ; 80:C83A-C846 (clears $0500-$05EF)

`80:C83A` has no caller of its own; it is the loop inside `80:C829`.

`80:C84B` — solve:

    if $0608 bit 15 clear: RTS                     ; 80:C84B-C850 (RTS at 80:C84A)
    $062E = $0040                                  ; 80:C852-C855
    X = $0500 + $0600                              ; 80:C858-C85F (node n; X+$10 = node n+1)
    N[n+1].x = $040C - ($0400 & 1)                 ; 80:C860-C86A (LSR of $0400 -> carry, DEC)
    $80 = N[n+1].x - N[n+1].px                     ; 80:C86C-C86F (read again at 80:D53B on one path)
    N[n+1].y = $040E                               ; 80:C871-C874
    if ((N[n+1].y - N[n+1].py) | $80) != 0:
        N[n+1].f |= $4000                          ; 80:C876-C882
    JSR 80:D391                                    ; 80:C884: lure part, corner maintenance, lure orientation
    segment loop                                   ; 80:C887-CA94
    copy-back, RTS                                 ; 80:CA97-CAED

**Budget and abort.** `$062E` is set to `$40` per solve and decremented at
three places: `80:D087` (corner finder, once per re-walk), `80:D804`
(corner maintenance, pair push-out step) and `80:D956` (single push-out
step); each jumps to `80:C847` when it reaches 0 (`80:D08F`, `80:D809`,
`80:D95B`). The segment loop has no counter of its own, and neither have
the lure part's push-out loop, NODE1_OUT and the escape loop of the lure
orientation; what ends each of those three:

- **Push-out** `80:D452-D46C` and NODE1_OUT `80:DAB8-DAD0` step one pixel
  (`±1` on one axis, 16-bit, wrapping) until `81:8800` reports a free
  pixel. `81:8800` takes X modulo 512 and maps every Y onto a map row
  (`81:8804-8814`: Y ≥ `$8000` → pixel row 7 of border row −1, `$200`
  ≤ Y < `$8000` → pixel row 0 of border row 64), so a horizontal walk
  repeats the same 512 pixels and a vertical walk passes every map row
  once per 65536 steps. A horizontal walk ends within 511 steps unless
  its pixel row is solid all the way across; a vertical walk ends within
  65535 steps unless its pixel column is solid in all 512 map rows and in
  both border rows. Nothing in the code bounds them otherwise (no
  `$062E`). In the 49 field maps as decoded (before objects draw) no pixel
  column is solid top to bottom; the only fully solid pixel rows are rows
  0-287 of field `$3E`, with its border row −1
  (`tools/physcheck/full_solid_lines.py`, over `81:99C8` and the
  `80:B1AB`/`80:B1CB` edge tables).
- **TURN3's escape loop** `80:DB98-DBC7` changes only A: `(A ± 4) &
  $80FC`, bit 15 fixed (`80:DB98-DBA5`). Its exits depend on A alone,
  since `80:D2FF` reads only A's low byte, node 0 and the map, and
  `81:88A6` only the pixel `80:D2FF` leaves in `$C0/$C2`. So it is periodic
  with 64 steps: it leaves within 63 steps (the 64th tries the start,
  which was blocked with the start's own kind) or never, when every other
  orientation is blocked by a cell of the start cell's kind.

    80:C847: JMP 80:BE93
    80:BE93: REP #$30; S = $96; $0608 &= $1000; RTS   ; 80:BE93-BEA1

`$96` was saved by `80:BEA2` (`80:BEA6-BEA7`), so the `RTS` leaves the
whole per-frame line update; the line is gone (bit 15 clear), the node
array is not touched.

#### Lure part (`80:D391-D6E9`)

A, X and Y are 16-bit throughout (`REP #$30` at `80:D391`, `80:D521`; the
callees `81:8800`, `81:8858` return 16-bit; census `mx=00` at
`80:D41F-D429`). "lure" = `$0500/$0502`
(node 0), "hook" = `$050C/$050E` (node 0's `.cx/.cy`).

Entry (`80:D391-D3B2`):

    $0608 &= $FBFF                                   ; 80:D391-D399 (bit 10 cleared every solve)
    if $060C != 0: goto 80:D6EA                      ; 80:D39C-D39F (hooked on an actor)
    t = $0608 & $E000
    if t >= $C000: goto FLOOR                        ; 80:D3A1-D3A7 (hooked)
    if t == $8000 and neg($86): goto FLOOR           ; 80:D3A9-D3B0
    goto 80:D6EA                                     ; 80:D3B2

`$86` is an input from the caller, tested only in the `$8000` state (line
out, neither hooked nor flying). Two callers set it for the solver:
`80:C06C-C06F` stores `$FFFF` (re-hook at a corner, `80:BFDC`, jumped to
from the retracting code at `80:C19B`) and `80:C1D8-C1DF` stores the angle
`80:8D00(...) & $3FF` (retracting; bit 15 clear, so the lure part is
skipped). The flying step loop uses `$86` as its counter (`80:C29A`,
`80:C2C9`). The other calls do not depend on `$86`: `t = $A000` (cast
`80:BFAD`, flying `80:C349`, and `80:C378` when entered from the flying
loop at `80:C3C7`/`80:C3CE`/`80:C3D5`) skips the lure part; `t = $C000`
(hook `80:C40C` after `80:C3DA-C3E3` clears bit 13 and sets bit 14, reel
`80:C5F7`, and `80:C378` entered from the hooked state at `80:C4EE`/
`80:C4F9`/`80:C52F`) runs it when `$060C = 0`. The actor hook's call
`80:C4C8` (`80:C446` uses the slot address stored at `80:C30E`) leaves at
`80:D39F`. The lure orientation reads `$86` too (`80:DA15`, `80:DAD2`).

FLOOR — moving floor (`80:D3B5-D41C`):

    k = k0; if k == 0: goto PUSH                     ; 80:D3B5-D3BB
    $0608 |= $0400                                   ; 80:D3BF-D3C5
    $0502 += $0440[2k]; $050E += $0440[2k]           ; 80:D3C8-D3D9 (lure Y, hook Y)
    $0508 |= $4000                                   ; 80:D3DC-D3E2
    if not CELL($050C, $050E):                       ; 80:D3E5-D3EF (hook pixel not solid: undo)
      $0608 &= $FBFF                                 ; 80:D3F1-D3F7
      $0502 -= $0440[2k]; $050E -= $0440[2k]         ; 80:D3FA-D413 (k re-read from $0509)
      $0508 &= $BFFF                                 ; 80:D416-D41C

PUSH — lure body inside a wall (`80:D41F-D49D`):

    if CELL($0500, $0502):                           ; 80:D41F-D429; w = returned X
      k2 = w & 7                                     ; 80:D42B-D430
      a = $0502 - $0440[2·k2]                        ; 80:D431-D435
      if a != $0506: up = (a >= $0506)               ; 80:D438-D43E (carry of SBC $0506)
      else:          up = not neg($0440[2·k2])       ; 80:D441-D447 (EOR #$8000; ASL)
      s = up ? $0001 : $FFFF;  $80 = s               ; 80:D448-D450 (LDA #0; SBC #0; ASL; INC)
      repeat:                                        ; 80:D452-D46C (no counter)
        $050E -= s; $0502 -= s
      until not SOLID($0500, $0502)
      if CELL($050C, $050E): goto KIND (w = that X) ; 80:D46E-D478, 80:D49D
      $050C = $0500; $050E = $0502 + s               ; 80:D47A-D486
      $80 = (s & 4) + 2                              ; 80:D489-D490 (2 for s = 1, 6 for s = -1)
      $0608 = ($0608 & $FFF8) | $80                  ; 80:D492-D49A
      goto KIND (w = X from the CELL at 80:D474)     ; 80:D49D

HOOK — lure body free (`80:D49F-D4F5`):

    if CELL($050C, $050E): goto KIND (w = X)         ; 80:D49F-D4A9
    if CELL($050C, $050E + 1):                       ; 80:D4AB-D4B6
      $80 = X                                        ; 80:D4B8 (full 16-bit cell word)
      if SOLID($0500, $0502 + 1): goto LOST          ; 80:D4BA-D4C5
      $0502 += 1; $050E += 1; w = $80; goto KIND     ; 80:D4C7-D4CF
    if CELL($050C, $050E - 1):                       ; 80:D4D1-D4DC
      $80 = X                                        ; 80:D4DE
      if SOLID($0500, $0502 - 1): goto LOST          ; 80:D4E0-D4EB
      $0502 -= 1; $050E -= 1; w = $80; goto KIND     ; 80:D4ED-D4F5
    goto LOST                                        ; 80:D4DC

LOST (`80:D4F7-D50D`):

    $0608 &= $9FFF                                   ; 80:D4F7-D4FD (not hooked, not flying)
    $86 = (($0508 & $00FF) << 2) ^ $0200             ; 80:D500-D50B (lure angle + 180°, 10-bit)
    goto CONVEYOR                                    ; 80:D50D (skips KIND)

KIND (`80:D50F-D51E`):

    $80 = (w & 7) << 8                               ; 80:D50F-D514 (TXA; XBA; AND #$0700)
    $0508 = ($0508 & $F8FF) | $80                    ; 80:D516-D51E

CONVEYOR (`80:D521-D583`):

    REP #$30                                         ; 80:D521
    k = k0; if k == 0: goto 80:D6EA                  ; 80:D523-D529 (via 80:D584)
    c = $0460[2k]; if c == 0: goto 80:D6EA           ; 80:D52B-D530
    if $0608 bit 0:                                  ; 80:D533-D539 (odd side, diagonal)
      a = $0608 + (neg($80) ? 0 : 1)                 ; 80:D53B-D53F (LDX $80; BMI; 16-bit INC)
      d = a & 6                                      ; 80:D540-D543
      P = ($0500 + 80:D56C[d], $0502 + 80:D574[d])   ; 80:D544-D553
      if not SOLID(P): ($0500, $0502) = P            ; 80:D554-D560
      else:            ($050C, $050E) = P            ; 80:D563-D569
      goto SIDE (80:D6AD)
    d = $0608 & 6; A = c; JMP (80:D5A3 + d)          ; 80:D57C-D581

`$80` at `80:D53B` depends on the path (the conveyor speed itself is used
only as the non-zero test):

| Path to `80:D521` | `$80` | Step |
|-------------------|-------|------|
| through KIND | `(w & 7) << 8` (`80:D514`) | +1 |
| LOST from `80:D4C5` | cell word at (`$050C`, `$050E`+1) (`80:D4B8`) | +1 unless bit 7 of the map byte to the right of that cell |
| LOST from `80:D4EB` | cell word at (`$050C`, `$050E`−1) (`80:D4DE`) | same |
| LOST from `80:D4DC` | hand `N[n+1].x − N[n+1].px` (`80:C86F`) | +1 if ≥ 0 (signed) |

The four handlers of table `80:D5A3` move the hook point along the
surface by `c` and set the unit vector `e = (−$82, $80)` from the lure
toward the surface:

| Side | Handler | Candidate `H` (X, Y) | `$80` | `$82` | `e` |
|------|---------|----------------------|-------|-------|-----|
| 0 (right) | `80:D5AB-D5BD` | `$050C`, `$050E − c` (`EOR #$FFFF; SEC; ADC`) | 0 | `$FFFF` | (+1, 0) |
| 2 (down) | `80:D5BF-D5CE` | `$050C + c`, `$050E` | 1 | 0 | (0, +1) |
| 4 (left) | `80:D5D0-D5DF` | `$050C`, `$050E + c` | 0 | 1 | (−1, 0) |
| 6 (up) | `80:D5E1-D5F1` | `$050C − c`, `$050E` | `$FFFF` | 0 | (0, −1) |

Common tail (`80:D5F3-D6AB`), `H` in X/Y:

    $C0 = H.x; $C2 = H.y                             ; 80:D5F3-D5F5
    if H.x >= $0200: goto 80:D6EA                    ; 80:D5F7-D5FB (via 80:D584; nothing changed)
    if H.y >= $0200: goto OFFMAP                     ; 80:D5FD-D601
    if not SOLID(H):                                 ; 80:D603-D607
      if SOLID(H + e):                               ; 80:D609-D617 (X - $82, Y + $80)
        hook = H + e; lure = H                       ; 80:D619-D629
      else:
        lure = H; $0508 ^= $1000                     ; 80:D62C-D63F (hook unchanged)
    else if not SOLID(H - e):                        ; 80:D641-D64F (X + $82, Y - $80)
      hook = H; lure = H - e                         ; 80:D651-D661
    else:
      $C0,$C2 = H - e; $C4,$C6 = H - 2e              ; 80:D663-D673
      if not CELL(H - 2e):                           ; 80:D675-D679
        hook = H - e; lure = H - 2e                  ; 80:D67B-D68F
      else if ((X ^ word[$0509]) & 7) == 0:          ; 80:D691-D698 (cell kind == k0)
        hook = H - 2e; $0508 ^= $1000                ; 80:D69A-D6AA (lure unchanged)
      (else nothing changes)
    goto SIDE                                        ; falls into 80:D6AD

OFFMAP (`80:D587-D5A0`), only from `80:D601`:

    $0608 = ($0608 & $9FFF) | $0100                  ; 80:D587-D590
    $86 = (($0508 & $00FF) << 2) ^ $0200             ; 80:D593-D59E
    goto 80:D6EA                                     ; 80:D5A0

SIDE — resting side (`80:D6AD-D6E9`), reached only from CONVEYOR:

    a = ($050E - $0502) & 3                          ; 80:D6AD-D6B7
    if a == 0: a = ($050C - $0500) & 2               ; 80:D6B9-D6C0
    $0608 = ($0608 & $FFF8) | $0400 | (a << 1)       ; 80:D6C3-D6D1 (ORA #$0400 at 80:D6CC)
    if $0500 != $0504 or $0502 != $0506:
      $0508 |= $4000                                 ; 80:D6D4-D6E7 (TSB)
    (falls into 80:D6EA)

For a hook point one pixel from the lure this gives the direction from
the lure to the hook (0 right, 2 down, 4 left, 6 up), always even; `dy =
±2` gives 4 and `dx = −3` gives 0 by the same masks. PUSH writes 2 or 6
the same way (`80:D489-D49A`), the re-hook `80:C023-C031` an even value
too. Odd values (bit 0, the diagonal branch at `80:D533`) are written by
the cast (`80:BF33`, kept by the hook at `80:C3DA-C3E3`) and by the
retracting path (`80:C1E9-C202`: `(($0508 + $90) & $E0) >> 5`, 8-bit
store).

Outputs of the lure part used later: `$0500/$0502`, `$050C/$050E`,
`$0508` (bits 10-8 kind, 14 moved), `$0608` bits 0-2, 8, 13-14, and `$86`
(read at `80:DA15` / `80:DAD2`). It also toggles `$0508` bit 12 and sets
`$0608` bit 10, which nothing reads (Node flags; `$0608` table).

#### Corner maintenance (`80:D6EA-DA06`)

Entered by falling through from the lure part (`80:D6E2`/`80:D6E7`) or by
`JMP` from `80:D3B2`, `80:D584`, `80:D5A0`. A, X and Y are 16-bit. Here
`solid(x, y)` is `CELL(x, y)` (Z clear when the pixel is solid) and
`cell` the low byte of the X it returns (`cell & 7` = kind).

Loop over the nodes from n down (`$90` = node address):

    p = $0600 + $0500                                      ; 80:D6EA-D6EE
    loop:  $90 = p                                         ; 80:D6F1-D6F3
      i = (p − $0500) >> 4
      if !neg(N[i].f): goto next                           ; 80:D6F4-D6F8  (bit 15)
      if (N[i−1].f & $80C0) == $80C0: PAIR(j = i−1)        ; 80:D6FB-D704, LDA $FFF8,X
      else:                           SINGLE(i)            ; 80:D706 → 80:D8B4
    next:  p = $90 − $10                                   ; 80:D9F9-D9FC
      if p <u $0500: goto ORIENT (80:DA07)                 ; 80:D9FF-DA02
      goto loop                                            ; 80:DA04

`$90` is re-read at `next`, and PAIR sets `$90 = j` (`80:D709-D70E`), so
a pair uses up two iterations. Node 0 is never maintained: bit 15 of
`$0508` is never set (Node flags). For the same reason node 1 never takes
the PAIR path. In effect the loop runs over i = n..1.

**SINGLE(i)** (`80:D8B4-D9F7`, X = `$90` = node i):

    k = (N[i].f >> 8) & 7                                  ; 80:D8B4-D8BD
    if k != 0 and (v = v(k)) != 0:                         ; 80:D8B9, 80:D8BE-D8C1
      d = N[i].y − N[i].cy                                 ; 80:D8C3-D8C6
      if d == 0 or neg(d ^ v):                             ; 80:D8C8-D8CD
        N[i].y += v;  N[i].cy += v;  N[i].f |= $4000       ; 80:D8CF-D8E4
        if !(N[i].f & $1000) and !neg((N[i].y − N[i].cy) ^ v):   ; 80:D8E6-D8F3
          N[i].y −= v;  N[i].cy −= v                       ; 80:D8F5-D903 (bit 14 stays set)
    $80 = 0                                                ; 80:D905
    while solid(N[i].x, N[i].y):                           ; 80:D907-D912
      PUSH_STEP(N[i], cell)                                ; 80:D914-D93D (below)
      N[i].y −= $80;  N[i].cy −= $80;  N[i].f |= $4000     ; 80:D93F-D954
      $062E −= 1;  if $062E == 0: JMP 80:C847              ; 80:D956-D95B
    if solid(N[i].cx, N[i].cy):                            ; 80:D95E-D969
      N[i].f = (N[i].f & $F8FF) | (cell & 7) << 8          ; 80:D9E7-D9F7
    else: REMOVE1(i)                                       ; 80:D96B-D9E5
    goto next

The move test only matters when `d = 0`. Otherwise `neg(d ^ v)` already
held, the shift leaves `y − cy` unchanged, and the move is kept. With
`d = 0`, the move is undone exactly when bit 12 is clear and `v > 0`.

**PAIR(j)**, with nodes j and j+1 = i (`80:D709-D8B1`, X = `$90` = node
j):

    k = (N[j].f >> 8) & 7                                  ; 80:D711-D71A
    if k != 0 and (v = v(k)) != 0:                         ; 80:D716, 80:D71B-D71E
      d = N[j].y − N[j].cy                                 ; 80:D720-D723
      if d == 0 or neg(d ^ v):                             ; 80:D725-D72A
        N[j].y += v;  N[j+1].y += v                        ; 80:D72C-D73A
        N[j].cy += v;  N[j+1].cy = N[j].cy                 ; 80:D73C-D744 (shared pivot Y)
        N[j].f |= $4000;  N[j+1].f |= $4000                ; 80:D746-D752
        if !(N[j+1].f & $1000):  keep = neg((N[j+1].y − N[j+1].cy) ^ v)   ; 80:D754-D761
        elif N[j].f & $1000:     keep = true                               ; 80:D765-D76A
        else:                    keep = neg((N[j].y − N[j].cy) ^ v)        ; 80:D76C-D774
        if !keep:                                          ; 80:D776-D794
          N[j].y −= v;  N[j+1].y −= v;  N[j].cy −= v;  N[j+1].cy −= v
    $80 = 0                                                ; 80:D796
    loop:                                                  ; 80:D798
      if !solid(N[j].x, N[j].y) and !solid(N[j+1].x, N[j+1].y): break   ; 80:D798-D7B0
      PUSH_STEP(N[j], cell)            ; cell of whichever probe hit ; 80:D7B2-D7DB
      N[j].y −= $80;  N[j+1].y −= $80                      ; 80:D7DD-D7EB
      N[j].cy −= $80;  N[j+1].cy = N[j].cy                 ; 80:D7ED-D7F4
      N[j].f |= $4000;  N[j+1].f |= $4000                  ; 80:D7F6-D802
      $062E −= 1;  if $062E == 0: JMP 80:C847              ; 80:D804-D809
    if solid(N[j].cx, N[j].cy):        ; node j's pivot only ; 80:D80C-D817
      N[j].f   = (N[j].f   & $F8FF) | (cell & 7) << 8      ; 80:D896-D8A6
      N[j+1].f = (N[j+1].f & $F8FF) | (cell & 7) << 8      ; 80:D8A8-D8AF
    else: REMOVE2(j)                                       ; 80:D819-D893
    goto next

After the moving-floor step, `N[j+1].cy = N[j].cy` whether the move was
kept or undone: the undo subtracts `v` from both after the add had set
them equal.

**PUSH_STEP(N, cell)**: the push direction is chosen once per corner (or
pair) and kept while `$80 ≠ 0`.

    k' = cell & 7;  v' = $0440[2k']                        ; 80:D7B2-D7B7 / 80:D914-D919
    if $80 == 0:                                           ; 80:D7BA-D7BC / 80:D91C-D91E
      r = N.y − v' − N.py           (SEC SBC, SEC SBC)     ; 80:D7BE-D7C5 / 80:D920-D927
      if r == 0:  up = !neg(v')                            ; 80:D7CC-D7D2 / 80:D92E-D934
      else:       up = (N.y − v') ≥u N.py   (carry of the 2nd SBC)
      $80 = up ? +1 : −1                                   ; 80:D7D3-D7DB / 80:D935-D93D
                    ; LDA #0; SBC #0; ASL; INC

The compare is unsigned 16-bit. A node at negative Y (above the map)
gives a different result than a signed compare would.

**REMOVE1(i)** (`80:D96B-D9E5`): the pivot of corner i is free.

    $0600 −= $10;  end = $0600 + $0501        ($80)        ; 80:D96D-D97B
    N[i].x, y, px, py = N[i+1].x, y, px, py                ; 80:D97D-D98B
    b = (N[i].f & $2000) ? $0010 : 0         ($82)         ; 80:D98D-D994 (AND, XBA, LSR)
    N[i].f = ((N[i+1].f | $4000) & $FFCF) | $0020 | b      ; 80:D996-D9A3
    N[i].len, cx, cy = N[i+1].len, cx, cy                  ; 80:D9BB-D9C5
    X = i+1
    while X <u end:   N[X] = N[X+1]  (all 8 words); X += 1 ; 80:D9C7-D9CF, 80:D9A7-D9C5
    N[X].x, y, px, py, f = N[X+1].x, y, px, py, f          ; 80:D9D1-D9E3

**REMOVE2(j)** (`80:D819-D893`): node j's pivot is free, so both nodes go.

    $0600 −= $20;  end = $0600 + $0501        ($80)        ; 80:D81B-D829
    N[j].x, y   = N[j+2].x, y                              ; 80:D82B-D831
    N[j].px, py = N[j+1].px, py               (sic: j+1)   ; 80:D833-D839
    b = (N[j].f & $2000) ? $0010 : 0          ($82)        ; 80:D83B-D842
    N[j].f = ((N[j+2].f | $4000) & $FFCF) | $0010 | b      ; 80:D844-D851  (bits 5-4 = 01 always)
    N[j].len, cx, cy = N[j+2].len, cx, cy                  ; 80:D869-D873
    X = j+1
    while X <u end:   N[X] = N[X+2]  (all 8 words); X += 1 ; 80:D875-D87D, 80:D855-D873
    N[X].x, y, px, py, f = N[X+2].x, y, px, py, f          ; 80:D87F-D891

(`X` is compared as a node address.) `end` is the address of the new last
corner n' plus 1, so the loop copies whole nodes up to n', and the tail
then moves the player node (`+0..+8` only) into the new slot n'+1. When
the removed node is the last corner (REMOVE1 with i = n, or REMOVE2 with
j = n−1), the loop does not run: the first copy has already moved the
player node into slot n'+1 (for REMOVE2 with `.px/.py` of old node n, the
`j+1` read above), and the tail writes `N[n+1] ← N[n+2]` (REMOVE1) or
`N[n] ← N[n+2]` (REMOVE2) into slots that are now past the end. With
n = 14, `N[16]` is `$0600-$0609` (the line state). A port that must match
WRAM byte for byte needs this over-read and over-write.

#### Lure orientation (`80:DA07-DC34`)

A, X and Y are 16-bit except `80:DADA-DB06`, the `LDA $0508` at
`80:DB69-DB6E` and the `STA $0508` at `80:DC1A-DC1F` (8-bit A, 16-bit
X/Y). The listing decodes `80:D6EA-DC34` with no overlapping decodes and
the census widths; its "gap 256 bytes" at `80:DC35-DD34` is the table
`80:DC35` (Tables). `D2FF(a)` below means `JSR 80:D2FF` with A = a; it is
true when the probe is blocked (carry set). `STORE(...)` is a jump: it
ends the routine through the `RTS` at `80:DC34` (from SEARCH: `JMP
80:DC1A` at `80:DA3B`, after `PLY/PLX`), so a successful SEARCH skips
NODE1_OUT and TURN45.

Dispatch on the line state:

    st = $0608 & $E000                                     ; 80:DA07-DA0A
    if st != $8000: goto TURN3          ; flying or hooked ; 80:DA0D-DA12
    ; st == $8000: line out, neither hooked nor flying
    if neg($86): SEARCH                                    ; 80:DA15-DA17
    NODE1_OUT; TURN45; return

At `80:DA15`, `st = $8000` comes from three places, each of which sets
`$86` first:

| Source | `$86` | Evidence |
|--------|-------|----------|
| retract solve `JSR 80:C84B` at `80:C1E1` | `80:8D00(N1 − N2) & $3FF`, the angle from node 2 to node 1 (differences pushed at `80:C1AD`/`80:C1BF`, before `80:C667` moves node 1) | `80:C1A6-C1DF` |
| re-hook solve at `80:C071` (`80:BFDC` path) | `$FFFF` | `80:C06C-C06F` |
| the lure part clearing bits 13-14 at `80:D4F7` or `80:D587` | `(($0508 & $FF) << 2) ^ $200` | `80:D500-D50B`, `80:D593-D59E` |

The third value makes TURN45 keep `a`: `((a·4 ^ $200) + $208) >> 2 & $FC
= a` for `a ≡ 0 mod 4`.

**SEARCH** (`80:DA19-DA40`, only when `$86` bit 15) looks for the nearest
orientation that `80:D2FF` accepts, keeping node 0 fixed:

    X = $7FFE;  Y = $40                                    ; 80:DA19-DA1C
    repeat:
      X = X + $8002                                        ; 80:DA1F-DA24
      o = neg(X) ? (−X) : X                                ; 80:DA25-DA2A
      c = ($0508 + o) & $FC                                ; 80:DA2B-DA2F
      if !D2FF(c): STORE(c)                                ; 80:DA32-DA3B (PHX/PHY around)
      Y −= 1
    until Y == 0                                           ; 80:DA3E-DA3F
    → NODE1_OUT

X runs 0, `$8002`, 4, `$8006`, 8, … The low byte of `o` is `2k` for even
try k and `−2k` for odd k. With `a ≡ 0 mod 4`, the 64 candidates are
a, a−4, a+4, a−8, a+8, …, a+124, a−128: every orientation once,
counter-clockwise first.

**NODE1_OUT** (`80:DA41-DAD0`) pushes node 1 out of a wall:

    $C0 = N1.x;  $C2 = N1.y                                ; 80:DA41-DA49
    if !SOLID(N1.x, N1.y): goto TURN45                     ; 80:DA4B-DA51
    $90 = $0510;  c = 80:D19E()                            ; 80:DA54-DA59
    if !neg(c): px = N2.py − N1.py;  py = N1.px − N2.px    ; 80:DA5E-DA6D
    else:       px = N1.py − N2.py;  py = N2.px − N1.px    ; 80:DA6F-DA7B
    if |px| ≥u |py|: sx = neg(px) ? −1 : +1;  sy = 0       ; 80:DA7E-DA90, 80:DAA6-DAB6
    else:            sx = 0;  sy = neg(py) ? −1 : +1       ; 80:DA92-DAA4
    do N1.x += sx;  N1.y += sy                             ; 80:DAB8-DACB ($80 = sx, $82 = sy)
    while SOLID(N1.x, N1.y)                                ; 80:DACC-DAD0

`(px, py)` is perpendicular to last frame's segment node 1 → node 2. The
sign from `80:D19E` picks the half-plane. The direction's dot product
with `(node 1 − N1.p)` is `−c`, apart from the 8-bit truncation and the
moving-floor Y correction inside `80:D19E`. So the push heads back toward
the line through last frame's segment. Sign 0 counts as +1 (`ASL; LDA #0;
SBC #0; EOR #$FFFF; ORA #1`). The loop has **no iteration limit** and
does not use `$062E`; only the map ends it (Top level, "Budget and
abort"). Node 1's flags are not touched here.

**TURN45** (`80:DAD2-DB20`) places node 0 behind node 1. It turns by at
most `$20` (45°) per solve:

    t = ((($86 + $208) & $FFFF) >> 2) & $FC     (8-bit AND)  ; 80:DAD2-DADC
    a = $0508 & $FF
    d = (t − a) & $FC                                      ; 80:DADF-DAE3 (8-bit)
    if d == 0:              new = t                        ; 80:DAE5
    else:
      e = (d + $20) & $FF                                  ; 80:DAE8-DAE9
      if e <u $41:          new = t                        ; 80:DAEB-DAED
      elif !(e & $80):      new = (a + $20) & $FF          ; 80:DAEF-DAF4, 80:DAFC-DAFF
      else:                 new = (a − $20) & $FF          ; 80:DAF6-DAFA
    $0508.lo = new & $FC                                   ; 80:DB00-DB03 (8-bit STA)
    N0.x = N1.x − 80:DC35[new & $FC].dx                    ; 80:DB06-DB13
    N0.y = N1.y − 80:DC35[new & $FC].dy                    ; 80:DB16-DB1D
    return                                                 ; 80:DB20 → 80:DC34

`t` is the 10-bit `$86` turned by `$200` (180°) and rounded to the nearest
4-step (`+8`, then `>> 2` and `& $FC`). By `d`: `$04..$20` and `$E0..$FC`
snap to `t`; `$24..$5C` give `a + $20`; `$60..$DC` give `a − $20`, which
includes targets 135°-174° clockwise ahead. `TAX`/`TXA` with 8-bit A and
16-bit X carry the hidden B byte, but only the low byte reaches `$0508`,
and the `AND #$00FC` at `80:DB08` clears the rest. This path does not set
node 0's or node 1's moved bit.

**TURN3** (`80:DB23-DC1F`, flying or hooked) keeps node 0 fixed, turns at
most 3 steps of 4 toward node 2, and places node 1:

    t = ((80:8D00(N2.x − N0.x, N2.y − N0.y) + 8) >> 2) & $FC   ; 80:DB23-DB40 ($80)
    d = (($0508 & $FC) − t) & $FC                          ; 80:DB42-DB4E
    if !(d & $80): dir = $8000;  m = d                     ; 80:DB4B, 80:DB51-DB54
    else:          dir = 0;      m = $100 − d              ; 80:DB56-DB5C
    s = min(m >> 2, 3)                                     ; 80:DB5D-DB64
    PUSH s                                                 ; 80:DB67
    A = dir | ($0508 & $FF)                                ; 80:DB68-DB6E (8-bit LDA; B = dir >> 8)
    if !D2FF(A): goto FREE                                 ; 80:DB70-DB73
    ; the current orientation is blocked
    cell0 = 81:88A6($C0, $C2)                              ; 80:DB75-DB7F (stack: A, cell0, s)
    cs = 80:DD35() & $8000                                 ; 80:DB81-DB87 ($80)
    if neg(cs ^ dir): s = 0                                ; 80:DB89-DB90
    A = (A & $FC) | cs                                     ; 80:DB92-DB96
    loop:                                                  ; 80:DB98
      A = (neg(A) ? A + 4 : A − 4) & $80FC                 ; 80:DB98-DBA8
      s −= 1                                               ; 80:DBA9-DBAC
      if !D2FF(A): goto FREE                               ; 80:DBAE-DBB2 → 80:DBDA
      if (81:88A6($C0, $C2) ^ cell0) & 7 == 0: goto loop   ; 80:DBB4-DBC7
      $0608 = ($0608 & $9FFF) | $0200                      ; 80:DBC9-DBD2 (cut)
      drop stack;  goto NODE1_OUT                          ; 80:DBD5-DBD7
    FREE:                                                  ; 80:DBDA-DBDB
      POP s;  if s == 0 or neg(s): STORE(A)                ; 80:DBDB-DBE4
      A = (dir' ? A − 4s : A + 4s) & $80FC   (dir' = bit 15 of A)   ; 80:DBE6-DBF5
      if !D2FF(A): STORE(A)                                ; 80:DBF8-DBFB
      repeat 64 times:                                     ; 80:DBFD-DC18
        A = (neg(A) ? A + 4 : A − 4) & $80FC
        if !D2FF(A): STORE(A)
      STORE(A)                                             ; falls through with the last A
    STORE(A):                                              ; 80:DC1A-DC31
      $0508.lo = A & $FF                                   ; 8-bit STA
      N1.x = $8C;  N1.y = $8E          ; from the last D2FF call = N0 + 80:DC35[A & $FC]
      N1.f |= $4000
    return                                                 ; 80:DC34

Notes for an exact port:

- `dir = $8000` means `a` is 0..`$7C` clockwise of `t`, and FREE then
  turns by −4s, toward `t`. The escape loop (`80:DB98`) and the step-back
  loop (`80:DC00`) step +4 when bit 15 is set. In the escape loop bit 15
  is the cross-product sign `cs`, not `dir`.
- **Unblocked start** (`80:DB73` → FREE): with s = 0, `$0508` is
  unchanged and node 1 is re-placed at `N0 + 80:DC35[a]`. Otherwise one
  jump of 4s is tried, then 4-steps back toward the start until `80:D2FF`
  passes. The start passed, so at most s steps back are needed. The
  64-step limit only matters after an escape.
- **Blocked start**: the escape loop has no step limit. It ends when an
  orientation passes, or when the blocking cell's **kind bits** (`& 7`,
  from `81:88A6` at `$C0/$C2`) differ from `cell0`; it repeats after 64
  steps, so it ends within 63 or never (Top level, "Budget and abort"). In that case it cuts:
  bit 9 set, bits 14 and 13 cleared. s may go negative (`BMI` at
  `80:DBE4`), which skips the FREE jump.
- **After a cut**, NODE1_OUT runs with node 1 where it was on entry;
  TURN3 never moved it. TURN45 then moves node 0. At that point `$86`
  holds what the last `80:DDE9` call stored at `80:DE1D`: `|$8E − $8A| =
  |80:DC37[c]|` (0..12) for the last probed `c` whose trace got past
  `80:DDE9`'s early exit. If no such call happened this solve, it keeps
  the caller's value. So `t = $80` for 0..7 and `t = $84` for 8..12. The
  same holds when SEARCH fails all 64 tries, where an untouched `$FFFF`
  also gives `t = $80`. The free lure inherits this angle and node 0
  (`80:C748-C751`, `80:C734-C745`).
  The values in full, from the code: the lure orientation runs inside
  `JSR 80:D391` (`80:C884`), before the segment loop, and nothing earlier
  in the solve calls `80:DDE9` (its only callers are `80:C8A8`, segment
  loop, and `80:D31F`, in `80:D2FF`, whose callers are all in the lure
  orientation). A probe leaves `$86` unchanged only when `$8C ≥ $200`
  (`80:D31A`, end x off the map) or both `$8A` and `$8E` are ≥ `$200`
  (`80:DDEF-DDFB`, node 0 and the end off the map's rows); every other probe
  of the solve sets it to `|80:DC37[c]|` ≤ 12. SEARCH is entered only with
  `$86` bit 15, i.e. `$FFFF` from the re-hook (`80:C06C-C06F`; the other
  two `$8000`-state sources have bit 15 clear), so after a failed SEARCH
  `t` ∈ {`$80`, `$84`}. Before TURN3's cut, `$86` is what the line update
  passed: `0` from the flying step loop when all its steps were taken
  (`80:C29A-C2CB`), the steps not taken (1-3) when it left the loop for
  the hook (`80:C2AA`, `80:C2BC` → `80:C3C9`/`80:C3B3`), and in hooked
  frames whatever the last writer of `$86` earlier in the frame left (not
  traced). That value reaches TURN45 only if every probe of the solve
  passed the two early exits above, i.e. node 0 within 12 px of x = 512 with
  every tried end beyond it, or node 0 off the map's rows; otherwise `t` ∈
  {`$80`, `$84`}.
- Stack: `s` and `cell0` live at `$03,S`/`$05,S` relative to the pushes
  listed. Every path is balanced: `80:DBDA` and `80:DBE1` `PLX`,
  `80:DBD5-DBD6` `PLA`×2.

So which node moves depends on the path: TURN3 and a successful SEARCH
keep node 0 and place node 1 = node 0 + `80:DC35[a]` (`80:DC21-DC28`);
TURN45 moves node 0 = node 1 − `80:DC35[a]` (`80:DB0C-DB1D`) only on the
`$0608 & $E000 = $8000` path, which TURN3 also takes after its cut, and
after NODE1_OUT may have pushed node 1 out of a wall.

#### Segment loop (`80:C887-CA94`), remove, insert, cut

Listing note: `build/um.lst` shows "sub_00C8A5" with overlapping decodes
at `80:C8A5-C8AA`; that label is an over-read of the jump table at
`80:B8C4` (`tools/um_entries_ptrs.txt`). Read with `lin.py 80:C8A4
80:C8B0 --mx 00`: `80:C8A4 LDA $12,X`, `80:C8A6 STA $8E`, `80:C8A8 JSR
$DDE9`, `80:C8AB REP #$30`, `80:C8AD BCC $C8EC`. The census ran `80:C8AB`
with `mx=11` (`ref/census-24k/exec_mx.txt`): `80:DDE9` can return with
8-bit registers, which the `REP` undoes. Otherwise A, X and Y are 16-bit
in the loop, the remove, the insert, the cut, the split and keep tests and
the copy-back (`REP #$30` at `80:C84B`, `80:C8AB`, `80:C8EC`, `80:CB82`;
`80:8C30` returns 16-bit; census `mx=00` at `80:CA28-CB48`).

    $90 = $0510                                         ; 80:C887-C88A (node 1)
    LOOP:                                               ; 80:C88C
      p = $90
      if (N[p].f & $80C0) != $80C0:                     ; 80:C88E-C896
        $88 = N[p].x;  $8A = N[p].y                     ; 80:C898-C89E
        $8C = N[p+1].x; $8E = N[p+1].y                  ; 80:C8A0-C8A6
        JSR 80:DDE9; REP #$30                           ; 80:C8A8-C8AB
        if carry set (segment blocked):                 ; 80:C8AD
          JSR 80:CC20                                   ; 80:C8AF
          if $0470[$C5 & 7] bit 0: goto CUT (80:CB82)   ; 80:C8B2-C8C0 (byte table, X = kind)
          INSERT(p); carry set -> ABORT (80:C847)       ; 80:C8C3-C8C8
          N[p+1].px = N[p].px; N[p+1].py = N[p].py      ; 80:C8CB-C8D3
          N[p+1].f  = $C4 | $C000                       ; 80:C8D5-C8DA
          N[p+1].cx = $D8; N[p+1].cy = $DA              ; 80:C8DC-C8E2
          N[p+1].y  = $DE; N[p+1].x  = $DC              ; 80:C8E4-C8EA
          (N[p+1].len keeps the copy INSERT left; recomputed below, bit 14 is set)
    SPLIT:                                              ; 80:C8EC (also the CUT's return)
      REP #$30
      if SPLIT?(p) (80:CB06) returns carry set:         ; 80:C8EE-C8F1
        INSERT(p); carry set -> ABORT                   ; 80:C8F3-C8F8
        N[p+1].px = N[p].px; N[p+1].py = N[p].py        ; 80:C8FB-C903
        N[p+1].cx = N[p].cx; N[p+1].cy = N[p].cy        ; 80:C905-C90B
        g = (N[p].f & $BF3F) ^ $5000                    ; 80:C90D-C912
        N[p+1].f = g                                    ; 80:C915
        N[p].f   = g ^ $50C0                            ; 80:C917-C91A  (= (f & $BF3F) | $00C0)
        rx = N[p].x - N[p].cx; ry = N[p].y - N[p].cy
        if g bit 13:                                    ; 80:C91C-C91F
          N[p+1].x = N[p].cx + ry; N[p+1].y = N[p].cy - rx   ; 80:C921-C935
        else:
          N[p+1].x = N[p].cx - ry; N[p+1].y = N[p].cy + rx   ; 80:C937-C949
    UNWRAP:                                             ; 80:C94B
      if p == $0510: goto LENGTH                        ; 80:C94B-C952 (node 1 is never removed here)
      if N[p].f bit 15 clear: goto LENGTH               ; 80:C955-C957
      if ((N[p-1].f | N[p].f | N[p+1].f) & $4000) == 0: goto LENGTH   ; 80:C959-C961
      if (N[p-1].f & $80C0) == $80C0:                   ; 80:C963-C96C
        if KEEP?(p) (80:CAF0) returns carry clear: goto REMOVE        ; 80:C96E-C971
        goto LENGTH                                     ; 80:C973
      cross-product test (Unwrap): remove -> REMOVE, keep -> LENGTH  ; 80:C976-C9EA
    LENGTH:                                             ; 80:CA53
      if ((N[p].f | N[p+1].f) & $4000) != 0:            ; 80:CA53-CA5C
        if (N[p].f & $80C0) == $80C0: N[p].len = 1      ; 80:CA5E-CA6D
        else N[p].len = JSL 80:8C30(X = N[p+1].x - N[p].x,
                                    Y = N[p+1].y - N[p].y)   ; 80:CA6F-CA81
      $90 = p + $10                                     ; 80:CA83-CA89
      if ($90 - $0501) < $0600: goto LOOP               ; 80:CA8B-CA94 (i.e. while i <= n)
      goto COPYBACK                                     ; 80:CA97

The split gives node p+1 bit 14 and clears it on node p (`g` has bit 14
set, `g ^ $50C0` clears it again), flips bit 12 on node p+1 and turns
node p into the first node of a pair (Node flags); `N[p+1]` is node p's
offset from the shared pivot turned by 90°.

The trace call is not gated by the moved bits: every segment whose start
node is not in the `$80C0` state is traced on every solve
(`80:C88C-C8A8`; `80:DDE9` itself reads only `$88-$8E`, no `$90` or node
flags appear in `80:DD35-E31F`). Segment length, split test and unwrap
test for segment `i` all run before segment `i+1` is traced, so a corner
inserted at `i+1` is traced in the next pass of the same loop, and a
removal re-runs the segment before it.

**Remove** node `i` (`80:C9ED-CA50`):

    $90 = p - $10                                    ; 80:C9ED-C9F4 (q = node i-1)
    N[q].f &= $FFBF                                  ; 80:C9F6-C9FB (clear bit 6 of node i-1)
    $80 = $0600 + $0500                              ; 80:C9FD-CA04 (node n)
    X = q + $10                                      ; 80:CA06 -> 80:CA28-CA2D
    while X < $80:                                   ; 80:CA2E-CA30
      N[X] = N[X+$10] (all 8 words)                  ; 80:CA08-CA26
      X += $10
    N[X].x,y,px,py,f = N[X+$10].x,y,px,py,f          ; 80:CA32-CA44 (X = node n; 5 words)
    $0600 -= $10                                     ; 80:CA46-CA4D
    goto LOOP (with $90 = node i-1)                  ; 80:CA50

The player node is moved down as five words; its old slot is left as it
was.

**Insert** after node `p` (`80:CBC9-CC1F`):

    if $0600 >= $00E0: return carry set (no change)  ; 80:CBC9-CBCF, 80:CBC7
    $0600 += $10                                     ; 80:CBD1-CBD5
    X = $0600 + $04F0                                ; 80:CBD8-CBDC (old node n)
    N[X+$20].x,y,px,py,f = N[X+$10].x,y,px,py,f      ; 80:CBDD-CBEF (player node up; 5 words)
    while X > p  (CLC; SBC $90 gives X - p - 1, no borrow):   ; 80:CC19-CC1C
      N[X+$10] = N[X] (all 8 words); X -= $10        ; 80:CBF3-CC18
    return carry clear                               ; 80:CC1E-CC1F

Afterwards slot `p+$10` still holds a full copy of the old node `i+1` (or
the old player node when `p` was node n); the caller overwrites
everything but `.len`. `$0600` can reach `$E0`: n ≤ 14, corners are
nodes 2..14 (at most 13), and the player node is then node 15 at
`$05F0-$05F9` (`+0..+8`).

**Cut** at segment `i` (`80:CB82-CBC4`), after `80:CC20` found a corner in
a cell whose kind has `$0470` bit 0:

    N[p].x = $DC; N[p].y = $DE                       ; 80:CB84-CB8C
    N[p].f = (N[p].f & $783F) | $4000                ; 80:CB8E-CB96 (bit 15, 10-6 cleared)
    $0600 = $0600 + $0510 - p                        ; 80:CB98-CBA2 (= $10·(n+1-i))
    if ($0600 - 1) bit 15 clear:                     ; 80:CBA5-CBA6
      PHB; MVN $00,$00 with A = $0600-1, X = p, Y = $0510; PLB   ; 80:CBA8-CBAF
      (copies $0600 bytes, ascending, from node i to node 1)
    $0608 = ($0608 & $9FFF) | $0200                  ; 80:CBB0-CBB9 (not hooked, not flying, cut)
    $90 = p - $10                                    ; 80:CBBC-CBC2
    goto SPLIT (80:C8EC)                             ; 80:CBC4

So nodes `i..n` become nodes `1..n'` (`n' = n+1-i`): old node `i`, now at
the cut point and no longer a corner, is node 1, and the old nodes
`1..i-1` (the lure side) are gone. Nothing is copied into slot `n'+1`,
the new player slot: for `i ≥ 2` it still holds old node `n+2-i` until
`80:C860-C874` writes the hand there on the next solve (the copy-back of
this solve sets its `.px/.py` from that stale position). The loop goes on
at `SPLIT` with `$90 = p - $10`; for `i = 1` that is node 0 (`$0500`),
whose flags then go through `80:CB06` and `80:C955`.

#### Split and keep tests (`80:CB06`, `80:CAF0`, table `80:CB4B`)

Node flag bits 7-6 as these tests use them: `$8080` (bit 15 + bit 7) is
a corner that `SPLIT?` may split; `$80C0` (bits 7 and 6) is the first of
two nodes around one pivot: not traced (`80:C896`), length 1
(`80:CA68`), and the node after it is tested with `KEEP?` instead of the
cross product. Removing the second node clears bit 6 of the first again
(`80:C9F8`).

    SPLIT?(p) (80:CB06):
      if (N[p].f & $80C0) != $8080: return carry clear          ; 80:CB06-CB10 (80:CAEE)
      if ((N[p].f | N[p+1].f) & $4000) == 0: return carry clear ; 80:CB12-CB19
      j = p; $80 = N[p+1].x - N[p].x; $82 = N[p+1].y - N[p].y   ; 80:CB1B-CB27
      goto SIDE

    KEEP?(p) (80:CAF0), entered with carry set from the CMP at 80:C969:
      j = p - $10 (SBC #$0010 without SEC, exact)               ; 80:CAF0-CAF5
      $80 = N[p+1].x - N[j].x; $82 = N[p+1].y - N[j].y          ; 80:CAF6-CB02
      goto SIDE                                                 ; 80:CB04

    SIDE (80:CB29-CB48), on node j:
      $84 = ((N[j].x - N[j].cx) ^ (N[j].y - N[j].cy)) & $0008   ; 80:CB29-CB3A
      idx = (N[j].f bit 13) << 2 | (N[j].f bit 12) << 1 | $84    ; 80:CB3C-CB47
            (AND #$3000, LSR ×3, XBA, ORA $84)
      JMP (80:CB4B + idx)                                        ; 80:CB48

`80:CB4B` is 8 words (16 bytes, the "gap" after `80:CB48`):

| idx | bit 13 | bit 12 | `$84` | Target | Carry set when (16-bit, sign = bit 15) |
|-----|--------|--------|-------|--------|----------------------------------------|
| 0 | 0 | 0 | 0 | `80:CB64` | `neg($82 − $80)` |
| 2 | 0 | 1 | 0 | `80:CB77` | `neg($82 + $80)` |
| 4 | 1 | 0 | 0 | `80:CB77` | `neg($82 + $80)` |
| 6 | 1 | 1 | 0 | `80:CB5B` | `neg($80 − $82)` |
| 8 | 0 | 0 | 8 | `80:CB5B` | `neg($80 − $82)` |
| A | 0 | 1 | 8 | `80:CB6D` | `not neg($82 + $80 − 1)` |
| C | 1 | 0 | 8 | `80:CB6D` | `not neg($82 + $80 − 1)` |
| E | 1 | 1 | 8 | `80:CB64` | `neg($82 − $80)` |

(`80:CB5B-CB63`, `80:CB64-CB6C`, `80:CB6D-CB76`, `80:CB77-CB7F`; set
carry at `80:CB80`.) `SPLIT?` with carry set → split (`80:C8F3`); `KEEP?`
with carry clear → remove node `p` (`80:C971`), carry set → keep.

#### Unwrap cross product (`80:C976-C9EA`)

With `a = N[p+1] − N[p−1]` and `b = N[p] − N[p−1]` (per component):

    p1 = MUL(a.x, b.y)   -> $84                       ; 80:C976-C9A8
    p2 = MUL(a.y, b.x)                                ; 80:C9AA-C9DB
    s  = p2 - p1                                      ; 80:C9DC-C9DD (16-bit)
    if s == 0: REMOVE                                 ; 80:C9DF
    if ((s >> 2) ^ N[p].f) & $2000: REMOVE            ; 80:C9E1-C9E8 (neg(s) != bit 13)
    goto LENGTH                                       ; 80:C9EA

`s = b × a = b.x·a.y − b.y·a.x`. A corner is kept only when `neg(s)`
equals its flag bit 13; a collinear corner (`s = 0`) is removed.

    MUL(u, v):                                        ; first: 80:C976-C9A8
      Y = 0
      if neg(u): u = -u (EOR #$FFFF; INC); Y += 1     ; 80:C979-C985
      $80 = u
      if neg(v): v = -v; Y -= 1                       ; 80:C988-C994
      w = XBA(v) | $80                                ; 80:C995-C996
      STA $4202 (16-bit): $4202 = lo(u) | hi(v)
                          $4203 = lo(v) | hi(u)       ; 80:C998
      NOP; NOP; TYA; LSR (carry = Y bit 0)            ; 80:C99B-C99E
      r = $4216 (16-bit)                              ; 80:C99F
      if carry: r = -r                                ; 80:C9A2-C9A7
      return r

The second product repeats this at `80:C9AA-C9DB` with `u = a.y`,
`v = b.x`. The hardware multiplier is 8×8 unsigned (the write to `$4203`
starts it); the result is the true signed product only when both `|u|`
and `|v|` are below `$100`, otherwise the high bytes are OR-ed into the
other operand as shown. The sign is applied when exactly one operand was
negative (`Y` = ±1).

#### Copy-back (`80:CA97-CAED`)

    X = $0500 + $0600                                 ; 80:CA97-CA9E (node n)
    N[n+1].px = N[n+1].x; N[n+1].py = N[n+1].y        ; 80:CA9F-CAA5
    N[n+1].f &= $BFCF                                 ; 80:CAA7-CAAC
    sum = 0                                           ; 80:CAAE (Y)
    for i = n down to 1:                              ; 80:CAB1-CACE
      N[i].px = N[i].x; N[i].py = N[i].y
      N[i].f &= $BFCF                                 ; clears bit 14 and bits 5-4
      sum += N[i].len
    N[0].len = $000C                                  ; 80:CAD0-CAD3
    $0602 = sum                                       ; 80:CAD5
    N[0].px = N[0].x; N[0].py = N[0].y                ; 80:CAD8-CAE1
    N[0].f &= $BFFF                                   ; 80:CAE4-CAEA (bit 14 only)
    RTS                                               ; 80:CAED

#### Corner finder (`80:CC20`)

Turns the pixel that blocked segment i (node i → node i+1) into a new
corner. Entry: `JSR 80:CC20` from `80:C8AF`, M = 0, X = 0, right after
`80:DDE9` returned carry set. In: `$90` = node i; `$C0`/`$C2` = blocking
pixel X/Y (written by `80:DDE9`, Segment trace). Every other direct-page
cell it reads it writes first (`80:CC35`, `80:CC4A`, `80:CC8F`,
`80:CCA1`, `80:CFF0`). Out (M = 0, X = 0):

| Cell | Meaning on return |
|------|-------------------|
| `$C4` | flags for the new node (the caller stores `$C4` OR `$C000` into its `.f`, `80:C8D5-C8DA`): bit 13 = winding side w, bit 12 = node beside its pivot horizontally (1) or vertically (0), bits 10-8 = kind of the corner cell, bit 7 = primary placement kept (`80:D10B`); all other bits 0 |
| `$D8`/`$DA` | corner pixel (solid), becomes `.cx/.cy` (`80:C8DC-C8E2`) |
| `$DC`/`$DE` | new node position, one pixel beside `$D8/$DA` (`80:C8E4-C8EA`) |
| `$D0` | final direction sector code (below) |
| `$D2` | walk index 0/2/4/6; `$D4` = w·8 + walk index |
| `N[i].f` | bits 7-6 set to `11` when the alternate placement was used and node i's pivot is the same corner pixel (`80:D0EB-D101`) |

May not return: when the iteration budget `$062E` runs out it jumps to
`80:C847` (`80:D087-D08F`).

How the bytes were read. `build/um.lst` mis-decodes much of
`80:CC20-80:D390`:

- `80:CCDB-80:CE85` (the four wall walks) run with A 8-bit, X 16-bit; the
  listing shows them with "overlapping decode" junk from a second, M = 0
  flow into `80:CCDC`/`80:CD46`/`80:CDD0`/`80:CE37` that only exists in
  the tracer (the `BMI` after `JSR 80:CCA1`/`80:CD95`, see "The 8-bit
  fall-through" below). Read with `lin.py 80:CCDB 80:CE85 --mx 10`
  (re-entered at each `REP`/`SEP`). Census `ref/census-24k/exec_mx.txt`:
  `80:CCDB-CD01`, `CD0E-CD1C`, `CD29`, `CD45-CD61`, `CD7E-CD88`,
  `CDCF-CDF3`, `CE00-CE0E`, `CE1D`, `CE36-CE52`, `CE6D-CE77` ran with
  `mx=10`; `80:CD03-CD0C`, `CD2B-CD35`, `CDF5-CDFE`, `CE1F-CE26` with
  `mx=00`.
- `80:CCB8` / `80:CDAC` are listed as `BIT #$D0FF; ASL $8084` (M = 0,
  the caller's width carried over the `JSR`). `80:CE86` and `80:CF0D`
  start with `SEP #$20; REP #$10` and return with A 8-bit, so the real
  decode is `89 FF` `BIT #$FF`, `D0 0E` `BNE`, `84 80` `STY $80`, `C2 20`
  `REP #$20` … (`lin.py 80:CCB8 80:CCD8 --mx 10`). `80:CE86-80:CF93` read
  with `lin.py --mx 00` from each entry (lin.py follows their
  `SEP`/`REP`).
- `80:CF94-80:D115` is listed with X 8-bit (`mx=01`); it runs with
  M = 0, X = 0 (census `mx=00` on every executed address). Read with
  `lin.py --mx 00`.
- Data inside the range: jump table `80:CC99-CCA0`, tables `80:CEFD-CF0C`,
  `80:CF84-CF93`, `80:D0A7-D0AE`, `80:D116-D19D`, `80:D23F-D2FE`,
  `80:D37D-D390`.

Steps:

1. Winding side w (`80:CC20-CC35`):

       if N[i+1].f & $0020:                       ; 80:CC20-CC27
           w = N[i+1].f bit 4                      ; 80:CC29-CC2B: XBA; ASL -> bit 13
       else:
           w = neg(80:D19E())                      ; 80:CC2D-CC31: LSR; LSR moves bit 15 to 13
       $C4 = w << 13                               ; 80:CC32-CC35 (AND #$2000)

   Bits 5-4 of the end node are the winding hint the corner maintenance
   leaves on the node that takes a removed corner's slot (REMOVE1 /
   REMOVE2 in Corner maintenance; Node flags).
2. Direction sector of the segment, current positions (`80:CC37-CC5F`):

       dx = N[i+1].x - N[i].x; dy = N[i+1].y - N[i].y
       $D0 = 4·neg(dx) + 2·neg(dy) + (2·|dy| >= |dx|)   ; |v| by EOR #$FFFF; INC; compare unsigned (BCC 80:CC5C)
       ($80 = |dx|)

   "Sector code" in this section always means this form:
   `4·(dx < 0) + 2·(dy < 0) + (2|dy| ≥ |dx|)`. Bit 0 splits each quadrant
   at slope 1/2, not at 45°.
3. **Walk start** (`80:CC61`, also re-entered from step 8):

       Y = (w ? 8 : 0) | ($D0 & 6)                 ; 80:CC61-CC6D ($C5 & $20 >> 2, ORA $D0, AND #$0E)
       $D2 = 80:D186[Y] (word)                     ; 80:CC6E-CC71
       o = ((($C2 & $FFF8) << 3) | (($C0 >> 3) & $3F)) + $100   ; 80:CC73-CC8B, no clamp
       $C8 = $0000 (word)                           ; 80:CC8F STZ $00C8 (16-bit; $C9 stays 0 below)
       A = $0000; SEP #$20                          ; 80:CC8C, 80:CC92 (B = 0 for the 16-bit TAYs in the walks)
       Y = o; JMP (80:CC99 + $D2)                   ; 80:CC94-CC96, A 8-bit, X 16-bit

   | w | dx<0 | dy<0 | Y | `80:D186[Y]` | walk |
   |---|------|------|---|-------------|------|
   | 0 | 0 | 0 | 0 | 2 | `80:CD45` up / right |
   | 0 | 0 | 1 | 2 | 6 | `80:CE36` up / left |
   | 0 | 1 | 0 | 4 | 0 | `80:CCDB` down / right |
   | 0 | 1 | 1 | 6 | 4 | `80:CDCF` down / left |
   | 1 | 0 | 0 | 8 | 4 | `80:CDCF` |
   | 1 | 0 | 1 | A | 0 | `80:CCDB` |
   | 1 | 1 | 0 | C | 6 | `80:CE36` |
   | 1 | 1 | 1 | E | 2 | `80:CD45` |

   Jump table `80:CC99` = `CCDB CD45 CDCF CE36` (4 words; the word at
   `80:CCA1` is code).
4. The **wall walk** (Wall walks and slope routines), or the slope stub it
   hands over to, ends with M = 0, A = corner pixel X, register X = the
   corner's cell offset and `$C8` = its row in the cell, and jumps to
   `80:CF94`.
5. Corner and node position (`80:CF94-CFE7`):

       $D8 = A                                      ; 80:CF94
       k = MAP[X] & 7  (16-bit LDA $7E3FFF,X; AND #$0700)    ; 80:CF96-CF9A
       $C4 = ($C4 & $F8FF) | k << 8                  ; 80:CF9D-CFA6
       $DA = ((X >> 3) & $3F8 | $C8) - $20           ; 80:CFA8-CFB5 = row·8 + $C8
       $D4 = Y = (w ? 8 : 0) | ($D2 & $0E)           ; 80:CFB7-CFC4
       $DC = $D8 + 80:D156[Y]; $DE = $DA + 80:D16E[Y]          ; 80:CFC6-CFD4 (primary placement)
       $C4 = ($C4 & $EFFF) | (80:D156[Y] != 0 ? $1000 : 0)     ; 80:CFD6-CFE7

6. Sector of the new node seen from node i (`80:CFE9-D033`), two codes
   that differ only when the direction lies on a sector boundary:

       dy = $DE - N[i].y  (-> $82); dx = $DC - N[i].x   ; 80:CFE9-CFF5
       if dx == 0 and dy == 0: goto 9                   ; 80:D00E-D012
       Y = 4·(dx < 0) + 2·(dy < 0) + (2|dy| >= |dx|)    ; strict code, as in step 2
       X = 4·(dx <= 0) + 2·(dy <= 0) + (2|dy| > |dx|)   ; 80:CFF7-D033
                                                         ;  (dx = 0: X = 4 at 80:D014; dy = 0: X += 2 at 80:D029;
                                                         ;   2|dy| = |dx|: INY only, 80:D030-D033)

7. Same sector as before → done (`80:D034-D03A`): `if Y == $D0 or X ==
   $D0: goto 9` (16-bit `CPY/CPX $D0`).
8. Otherwise **walk again from the corner** (`80:D03C-D08F`):

       if X != Y:                                   ; 80:D03C-D040
           s0 = 80:D196[$D0]                         ; 80:D04B-D053
           dY = cdist(s0 - 80:D196[Y]);  dX = cdist(s0 - 80:D196[X])   ; 80:D054-D075
           if dX < dY: Y = X                          ; 80:D078-D07C (BCS keeps Y on a tie)
       $C0 = $D8; $C2 = $DA; $D0 = Y                ; 80:D07D-D085
       $062E -= 1; if 0: JMP 80:C847                ; 80:D087-D08F (budget, shared with the solver)
       JMP 80:CC61                                  ; step 3

   `cdist(t)` = `t & 7` if bit 2 of t is clear, else `((t ^ 7) + 1) & 7`
   (`BIT #$0004; EOR #$0007; INC; AND #$0007`), i.e. the circular
   distance 0..4 between two sector numbers. The subtraction is a 16-bit
   `SBC $D196,Y` (the byte after the entry is the high byte; only bits
   2-0 survive). `$82 = 80:D196[Y]` is stored at `80:D042-D048` and never
   read.
9. **Side test** (`80:D092-D0A4`, jump table `80:D0A7` by `$D2`):

       dx = $DC - N[i].x (-> $80); dy = $DE - N[i].y (-> $82)   ; 80:D092-D0A0
       keep = walk 0 (80:D0AF): !neg(dy + dx - 1)    ; CLC; ADC; DEC; BPL 80:D10B
              walk 2 (80:D0B9):  neg(dy - dx)        ; SEC; SBC; BMI 80:D10B
              walk 4 (80:D0C2):  neg(dx - dy)
              walk 6 (80:D0CB):  neg(dx + dy)
       if keep:                                      ; 80:D10B-D115
           $C4 = ($C4 & $FF3F) | $0080; RTS
       else (alternate placement, 80:D0D2-D10A):
           $DC = $D8 + 80:D15E[$D4]; $DE = $DA + 80:D176[$D4]
           $C4 ^= $1000                              ; 80:D0E4-D0E9
           if N[i].cx == $D8 and N[i].cy == $DA:
               N[i].f = (N[i].f & $FF3F) | $00C0     ; 80:D0EB-D101
           $C4 &= $FF3F; RTS                         ; 80:D103-D10A

   Node i with `.f & $80C0 = $80C0` is skipped by the segment loop
   (`80:C88E-C896`).

The placement offsets (`80:D156`/`80:D16E` primary, `80:D15E`/`80:D176`
alternate, index `$D4`) are under Tables. Exactly one of each (dx, dy)
pair is non-zero; bit 12 of `$C4` = 1 when the node sits beside its pivot
on the X axis, and the alternate placement flips it.

Example of the geometry (read from the tables, no extra code): segment
going right and down, blocking pixel below-left of it (cross > 0, w = 0)
→ walk `80:CD45` climbs the wall up and right to its top-right pixel, and
the primary placement puts the node one pixel above it (`$D4 = 2`).

#### Wall walks and slope routines (`80:CCA1-80:CF93`)

**Wall walks** `80:CCDB`, `80:CD45`, `80:CDCF`, `80:CE36`. In: Y = cell
offset, A 8-bit with B = 0, X 16-bit, `$C8 = 0`. All four are one loop
with different directions and tables; X = cell offset throughout, `s` =
shape, `$C8` = row inside the cell (8-bit writes; `$C9` stays 0 from
`80:CC8F`):

    X = Y                                            ; TYX
    loop:
      s = MAP[X] >> 3                                ; 8-bit LSR ×3
      if s == 0: goto exit
      if (s & $1E) == CLASS: goto STUB               ; slope pair, below
      r = T[s]                                       ; Y = s (TAY, B = 0)
      if r gives a row: $C8 = r; goto side
      v = MAP[X + V] & $F8
      if v != 0 and ROWS[v | VROW] & VBIT:
          X += V (16-bit); $C8 = CMOVE; goto loop
      $C8 = CFAIL
    side:
      h = MAP[X + H] & $F8
      if h == 0: goto exit
      if ROWS[h | $C8] & HBIT == 0: goto exit
      X += H; goto loop
    exit:                                            ; REP #$20
      A = ((X << 3) & $1F8) | XO                     ; = col·8 + XO
      JMP 80:CF94

| | `80:CCDB` (walk 0) | `80:CD45` (walk 2) | `80:CDCF` (walk 4) | `80:CE36` (walk 6) |
|---|---|---|---|---|
| loop head | `80:CCDC` | `80:CD46` | `80:CDD0` | `80:CE37` |
| empty cell → exit | `80:CCE3` | `80:CD4D` | `80:CDD7` | `80:CE3E` |
| CLASS → STUB | `$16` (22/23) → `80:CCCE` | `$12` (18/19) → `80:CD38` | `$14` (20/21) → `80:CDC2` | `$10` (16/17) → `80:CE29` |
| T, "gives a row" | `80:D136`, bit 7 clear (`80:CCEC-CCEF`) | `80:D116`, non-zero (`80:CD56-CD59`) | `80:D136`, bit 7 clear (`80:CDE0-CDE3`) | `80:D116`, non-zero (`80:CE47-CE4A`) |
| V, VROW, VBIT | +`$40` (below), row 0, bit 0 = column 7 (`80:CCF1-CCFF`) | −`$40` (above), row 7, bit 0 (`80:CD5B-CD6B`) | +`$40`, row 0, bit 7 = column 0 (`80:CDE5-CDF1`) | −`$40`, row 7, bit 7 (`80:CE4C-CE5A`) |
| move, CMOVE | `80:CD01-CD10`, 0 | `80:CD6D-CD7C`, 7 | `80:CDF3-CE02`, 0 | `80:CE5C-CE6B`, 7 |
| CFAIL | 7 (`80:CD12`) | 0 (`80:CD7E`) | 7 (`80:CE04`) | 0 (`80:CE6D`) |
| H, HBIT | +1 (right), bit 7 = column 0 (`80:CD16-CD27`) | +1, bit 7 (`80:CD82-CD93`) | −1 (left), bit 0 = column 7 (`80:CE08-CE1B`) | −1, bit 0 (`80:CE71-CE84`) |
| exit, XO | `80:CD29-CD35`, 7 | `80:CD29` (shared), 7 | `80:CE1D-CE26`, 0 | `80:CE1D` (shared), 0 |

Notes for a bit-exact port:

- The vertical test reads row 0 (`TAY` of `v` alone) or row 7 (`ORA
  #$07`); the horizontal test reads row `$C8` of the neighbour.
- A move only happens onto a non-empty cell, so `CMOVE` is always
  overwritten on the next pass and the "empty cell" exit can only fire on
  the start cell; it then exits with `$C8 = 0`.
- There is no bounds check: a wall that continues past row −4 or row 67
  makes the walk read `$7E:3Fxx` / `$7E:52xx`, and column moves wrap into
  the neighbouring row (`X ± 1`).
- Shapes ≥ 24 do not occur in any field map (scan in "The 8-bit
  fall-through" below); `T[24..31]` = 0.

**Slope stubs** `80:CCCE`, `80:CD38`, `80:CDC2`, `80:CE29`. Each walk hands
a cell of its slope pair to a stub placed just before it:

    REP #$30; A = STEP; JSR SUB; BMI LOOP; JMP 80:CF94

| Stub | STEP (`$82`) | SUB | LOOP |
|------|------|-----|------|
| `80:CCCE-CCD8` (walk 0, shapes 22/23) | `$FFC0` (−1 row) | `80:CCA1` | `80:CCDC` |
| `80:CD38-CD42` (walk 2, 18/19) | `$0040` | `80:CCA1` | `80:CD46` |
| `80:CDC2-CDCC` (walk 4, 20/21) | `$0040` | `80:CD95` | `80:CDD0` |
| `80:CE29-CE33` (walk 6, 16/17) | `$FFC0` | `80:CD95` | `80:CE37` |

`80:CCA1` / `80:CD95` (entered with A and the index registers 16-bit;
register X = cell offset):

    $82 = A                                          ; 80:CCA1 / 80:CD95
    80:CCA1: if $D0 & 1: JSR 80:CE86; Y = 7          ; 80:CCA3-CCB0
             else:       JSR 80:CF0D; Y = 1          ; 80:CCB2-CCB5
    80:CD95: if $D0 & 1: JSR 80:CF0D; Y = 0          ; 80:CD97-CDA4
             else:       JSR 80:CE86; Y = 6          ; 80:CDA6-CDA9
    ; A is 8-bit here (the callee's SEP #$20)
    if A != 0: goto 80:CCCA / 80:CDBE                 ; BIT #$FF; BNE (80:CCB8-CCBA / 80:CDAC-CDAE)
    $80 = Y (16-bit STY); REP #$20                    ; 80:CCBC-CCBE / 80:CDB0-CDB2
    return A = ((X << 3) & $1F8) | Y                  ; 80:CCC0-CCC9 / 80:CDB4-CDBD

On this path A ≤ `$1FF`, so the stub's `BMI` is not taken and it goes to
`80:CF94` with M = 0, `$C8` set by the callee.

`80:CE86` — follow a 2:1 slope chain to the right. In: X = cell offset,
`$82` = row step. Out: A 8-bit, X 16-bit, X = cell, `$C8` = row.

    SEP #$20; REP #$10                               ; 80:CE86-CE88
    a = MAP[X] & $F8                                 ; 80:CE8A-CE90
    do:                                              ; 80:CE9C-CEAF
        a ^= 8; $80 = a; Y = X; X += 1
        if (a & 8) == 0: X += $82 (16-bit)           ; 80:CEA2-CEAD
        a = MAP[X] & $F8                             ; 80:CE92-CE96
    while a == $80                                   ; 80:CE98-CE9A
    X = Y                                            ; 80:CEB1, last cell of the chain
    e = ($80 >> 3) & 7                               ; 80:CEB2-CEBC (expected next shape & 7; B = 0)
    $C8 = 80:CEFD[e]                                 ; 80:CEBF-CEC2
    case 80:CF05[e]:
      0: return A = 0                                ; 80:CEC4-CEC7 -> 80:CEFC
      1: v = MAP[X + 1] & 7; if ROWS[v] & $80: X += 1           ; 80:CEED-CEFC
         return A = ROWS[v] & $80
      2: X2 = X + $82; v = (MAP[X2] | 7) ^ $C8                   ; 80:CECD-CEE2 (B = 0 from LDA #$0000)
         if ROWS[v] & $02: return A = 2, X = X2                  ; 80:CEE3-CEE9 (PLY leaves X = X2)
         return A = 0 (X restored)                               ; 80:CEEB-CEEC

`80:CF0D` — the same to the left (`80:CF0D-CF83`): `X -= 1` per cell,
`X -= $82` when `(a & 8) != 0` (`80:CF27-CF34`), tables `80:CF84` (row)
and `80:CF8C` (case); case 1 tests `ROWS[MAP[X - 1] & 7] & $01` and
`DEX` (`80:CF74-CF82`); case 2 uses `X2 = X - $82` and `ROWS[v] & $40`,
returning A = `$40` (`80:CF54-CF73`). The four end tables, by the
expected next shape e, are under Tables ("slope chain ends").

The chain only ever matches the pair it started in, so e is one of the
stub's two shapes. Case 1 indexes `ROWS` with the **kind** bits (`AND
#$07` at `80:CEF1` / `80:CF78`, where case 2 uses `ORA #$07`): that reads
shape 0, whose rows are all 0, so case 1 never moves X and returns A = 0.
Per stub, a non-zero A is possible only in: `80:CCCE`/`80:CD38` with
`80:CF0D` ending at e = 23 / 19, and `80:CDC2`/`80:CE29` with `80:CE86`
ending at e = 20 / 16.

**The 8-bit fall-through at `80:CCCA` / `80:CDBE`.** The bytes after the
return path, `A9 FF FF 60` (`LDA #$FFFF; RTS`), only form that code with
A 16-bit, but the only way there is the `BNE` at `80:CCBA` / `80:CDAE`,
taken with A 8-bit. What would execute:

    80:CCCA  A9 FF        LDA #$FF
    80:CCCC  FF 60 C2 30  SBC $30C260,X     (ROM read)
    80:CCD0  A9 C0        LDA #$C0
    80:CCD2  FF 20 A1 CC  SBC $CCA120,X     (ROM read)
    80:CCD6  30 04        BMI 80:CCDC       (walk 0 loop, M = 1: coherent widths)
    80:CCD8  4C 94 CF     JMP 80:CF94       (with M = 1: mis-executes)

(also when `80:CCA1` was called from the walk-2 stub `80:CD3D`; the `BMI`
depends on the two ROM bytes and the carry the callee left).

    80:CDBE  A9 FF        LDA #$FF
    80:CDC0  FF 60 C2 30  SBC $30C260,X
    80:CDC4  A9 40        LDA #$40
    80:CDC6  00 20        BRK               (native BRK vector $FFE6 = $FFA0: RTI, 80:FFA0)
    80:CDC8  95 CD        STA $CD,X         (writes $40 to $00CD + X)
    80:CDCA  30 04        BMI 80:CDD0       (N = 0 from LDA #$40: not taken)
    80:CDCC  4C 94 CF     JMP 80:CF94       (with M = 1)

Neither path executes `RTS`, so the `JSR` return address stays on the
stack. Even the 16-bit reading (`LDA #$FFFF; RTS`, then `BMI` to the loop
head) would enter the walk loop with M = 0, which mis-decodes it. These
paths are not reachable with the shipped maps: replaying `80:CE86` and
`80:CF0D` from **every** cell of each stub's slope pair in all 49
distinct field maps (decompressed with `tools/um_fields.py`, edge rows
per `80:B15B`, marker pairs per `80:B03A-B061`) never returns A ≠ 0
(`tools/physcheck/slope_scan.py`; cases 2
were reached from 612 start cells, all with the tested pixel clear). The
listing has no store into `$7E:4000-51FF` other than the set-up writes
`80:B099`, `80:B0B2`, `80:B0EF`, `80:B11F` and `80:B172-B1A1` (searched:
long `STA $7E4xxx/$7E5xxx`, absolute `STA/STX/STY/STZ $4000-$51FF`
outside the `$42xx/$43xx` registers, `MVN/MVP` into bank `$7E`, none
into the map), so the scanned maps are the maps the solver sees. A port
can treat A ≠ 0 there as unreachable. The normal path of
`80:CCA1`/`80:CD95` is reachable (a walk meeting a slope cell of its
pair).

#### Cross product `80:D19E`

Cross product of a blocking pixel with the old segment. In: `$90` = node
i, `$C0`/`$C2` = pixel. Out: A = cross (16-bit, N = bit 15 from the final
`SBC`), `$C4` = adjusted pixel Y, `$80` = first product. Uses
`$4202/$4203/$4216`. Callers `80:CC2D` (corner finder), `80:DA59`
(NODE1_OUT, `$90 = $0510` there).

    REP #$30                                           ; 80:D19E
    col = $C0 >> 3   (not masked: $C0 >= $200 would carry into the row)  ; 80:D1A0-D1A5 -> $80
    y = $C2; if y >= $200 (unsigned):                   ; 80:D1A7-D1B4
        y = neg($C2) ? 0 : $FFFF                        ; ASL; LDA #0; SBC #0
    c = $7E:4100[((y & $1F8) << 3) | col] & $FF         ; 80:D1B5-D1C2 (row clamped to 0 / 63)
    $C4 = c >= 8 ? $C2 - $0440[2·(c & 7)] : $C2         ; 80:D1C5-D1D9 (pixel Y last frame on a moving floor)
    a1 = N[i+1].py - N[i].py; b1 = $C0 - N[i].px       ; 80:D1E0-D1F4
    p1 = MUL(a1, b1) -> $80                             ; 80:D1EC-D20B
    a2 = N[i+1].px - N[i].px; b2 = $C4 - N[i].py       ; 80:D210-D225
    p2 = MUL(a2, b2)                                    ; 80:D21B-D237
    return A = p2 - p1                                  ; 80:D239-D23C (SEC; SBC $80)

`MUL(a, b)`: `|a|`, `|b|` by `EOR #$FFFF; INC` on a negative (bit 15)
difference, Y counts +1 / −1 for the signs; `STA $4202` (16-bit: low byte
to `$4202`, high byte to `$4203`, which starts a multiply) then `STA
$4203` (16-bit: low byte of `|b|` to `$4203`, which starts the multiply
again, high byte to `$4204`); `NOP; NOP; TYA; LSR`; `LDA $4216` (word).
Result = `(|a| & $FF) · (|b| & $FF)`, negated (16-bit) when exactly one
of a, b was negative (bit 0 of Y, `BCC` past the negation). Only the low
bytes of the magnitudes count.

So `cross = Δx·(hy − py_i) − Δy·(hx − px_i)` on last-frame node positions
(with the 8-bit truncation above, wrapping at 16 bits); with Y down, a
positive value means the pixel lies to the right of the directed segment
as drawn on screen. w = 1 when bit 15 is set.

#### Lure outline probe `80:D2FF`

In: A = lure angle (low byte used; 4-steps, `& $FC`), M = X = 0. Out:
carry set = blocked, `$C0`/`$C2` = the blocking (or last probed) pixel,
A preserved (`PHA` `80:D2FF`, `PLA` `80:D370`/`80:D37B`), X and Y
clobbered, `$88/$8A` = node 0, `$8C/$8E` = line end on the lure for that
angle. When it calls `80:DDE9` (only for `$8C <u $200`) and the trace
gets past its early exit, it also leaves `$80-$86`, `$C8` and `$F8-$FF`
changed, in particular **`$86` = `|$8E − $8A|`** (`80:DE1D`; Segment
trace). Callers `80:DA34`, `80:DB70`,
`80:DBAF`, `80:DBF8`, `80:DC11` (Lure orientation).

    k = A & $FC                                         ; 80:D300-D303
    $88 = N[0].x; $8A = N[0].y                           ; 80:D304-D312
    $8C = N[0].x + 80:DC35[k]; $8E = N[0].y + 80:DC37[k] ; 80:D309-D318
    if $8C >= $200 (unsigned):                           ; 80:D31A-D31D
        $C0 = $8C; $C2 = $8E; return C = 1               ; 80:D372-D37C
    JSR 80:DDE9 (segment $88/$8A -> $8C/$8E)             ; 80:D31F
    REP #$30                                             ; 80:D322 (80:DDE9's clear exit at 80:DEAC returns M = X = 1; census mx=11 here)
    if C: return C = 1 ($C0/$C2 from 80:DDE9)            ; 80:D324
    q = (a & $C0) >> 4                                   ; 80:D326-D32F (0, 4, 8, $C)
    $C0 = $8C + 80:D37D[q]; $C2 = $8E + 80:D37F[q]       ; 80:D331-D341
    if SOLID($C0, $C2): return C = 1                     ; 80:D343-D34C (JSL 81:8800)
    if (a & $3C) == 0: return C = 0                      ; 80:D34E-D354
    $C0 = $8C + 80:D381[q]; $C2 = $8E + 80:D383[q]       ; 80:D356-D366
    return C = SOLID($C0, $C2)                           ; 80:D368-D36F (Z from AND #$00FF at 81:884C)

| quadrant `a >> 6` | q | first probe | second probe |
|---|---|---|---|
| 0 (+x … +y) | 0 | (+1, 0) | (0, +1) |
| 1 | 4 | (0, +1) | (−1, 0) |
| 2 | 8 | (−1, 0) | (0, −1) |
| 3 | `$C` | (0, −1) | (+1, 0) |

The offsets are the five (x, y) word pairs at `80:D37D-80:D390` (Tables);
the second probe reads the next quadrant's pair. The second probe is
skipped when the angle is a multiple of `$40`.

#### Cross product `80:DD35`

Caller: `80:DB81` only (TURN3), after `80:D2FF` returned carry set
(`80:DB70-DB73`), so `($C0, $C2)` is the first solid pixel `80:DDE9`
found, one of `80:D2FF`'s own probe pixels (`80:D33F-D341`,
`80:D364-D366`) or the probe end `($8C, $8E)` unclamped when `$8C ≥ $200`
(`80:D372-D378`). The caller keeps only bit 15 of the result (`AND
#$8000`, `80:DB84`).

Contract:

- In: `$C0`/`$C2` = pixel `c` (16-bit, may lie outside the map); node 0
  and node 1 `+4/+6` (`$0504/$0506`, `$0514/$0516`); `$0440[]`; the map;
  D = 0. Any M/X (it sets 16-bit).
- Out: A (16-bit) = the cross product below; N, V, Z, C from its final
  `SBC`. M = X = 16-bit.
- Scratch: `$80` (column, then the first product), `$C4`. X = kind·2 or
  the cell index; Y = `0`, `1` or `$FFFF` (sign count of the second
  product).

```
REP #$30                                                    ; 80:DD35
x = $C0
if x >= $200 (16-bit unsigned):                             ; 80:DD37-DD3C
    x = (x bit 15) ? 0 : $1FF                               ; 80:DD3E-DD45 (ASL; LDA #0; SBC #0; AND #$1FF)
$80 = x >> 3                                                ; 80:DD48-DD4B
y = $C2
if y >= $200 (unsigned):                                    ; 80:DD4D-DD52
    y = (y bit 15) ? 0 : $FFFF                              ; 80:DD54-DD58 (no AND here)
i = ((y & $01F8) << 3) | $80                                ; 80:DD5B-DD63 (rows clamped to 0..63)
v = $7E:4100[i] & $FF                                       ; 80:DD64-DD68 (16-bit read, low byte kept)
$C4 = (v >= 8) ? $C2 - $0440[2·(v & 7)] : $C2               ; 80:DD6B-DD7F (shape ≠ 0: undo this
                                                            ;   frame's vertical motion of that kind)
p1 = smul($0516 - $0506, $C0 - $0504)                       ; 80:DD81-DDB1 (unclamped $C0)
$80 = p1                                                    ; 80:DDB2
p2 = smul($0514 - $0504, $C4 - $0506)                       ; 80:DDB4-DDE4
A = p2 - p1  (16-bit, SEC; SBC $80); RTS                    ; 80:DDE5-DDE8
```

`smul(a, b)` (both 16-bit, hardware multiply `80:DD92-DDDC`):

```
Y = 0
if a bit 15: a = -a (EOR #$FFFF; INC); Y += 1               ; 80:DD84-DD91 / DDB7-DDC4
16-bit STA $4202 <- a        ; $4202 = lo(a), $4203 = hi(a)  ; 80:DD92 / DDC5
if b bit 15: b = -b; Y -= 1                                  ; 80:DD95-DDA1 / DDC8-DDD4
16-bit STA $4203 <- b        ; $4203 = lo(b) (restarts the multiply), $4204 = hi(b)
                                                             ; 80:DDA2 / DDD5
NOP; NOP; TYA; LSR           ; carry = Y bit 0 = exactly one operand negative
p = $4216 (16-bit) = lo(a)·lo(b)                             ; 80:DDA9 / DDDC
if carry: p = -p (16-bit)                                    ; 80:DDAC-DDB1 / DDDF-DDE4
```

Only the low byte of each magnitude is multiplied. When every difference
is below 256 in magnitude the result is

`A = (n1.x − n0.x)·(c.y' − n0.y) − (n1.y − n0.y)·(c.x − n0.x)` (mod
`$10000`),

with `n0`, `n1` = nodes 0 and 1 at `+4/+6` and `c.y' = $C4`. In the
angle convention (y down, clockwise), A > 0 when `c − n0` lies clockwise
of `n1 − n0`. It is the pattern of `80:D19E` on nodes 0 and 1, with the
x clamp that `80:D19E` lacks (`80:D1A0-D1A5` has no `CMP #$0200`).

#### Segment trace `80:DDE9`

Contents of `80:DDE9-80:E283` (every byte is accounted for: the
listing's gaps are tables, dumped with `lin.py bytes`):

| Range | Kind | What | Entered from |
|-------|------|------|--------------|
| `80:DDE9-DE78` | code | set-up and dispatch | `JSR` at `80:C8A8`, `80:D31F` |
| `80:DE57-DE5E` | data | quadrant jump table (4 words) | `JMP ($DE57,X)` at `80:DE54` |
| `80:DE79-DF16` | code | quadrant +x +y (both octants) | `80:DE57[0]` |
| `80:DF17-DFB3` | code | quadrant −x +y | `80:DE57[1]` |
| `80:DFB4-E051` | code | quadrant +x −y | `80:DE57[2]` |
| `80:E052-E0EE` | code | quadrant −x −y | `80:DE57[3]` |
| `80:E0EF-E0FE` | data | row masks for the downward vertical trace | `80:E110`, `80:E136` |
| `80:E0FF-E179` | code | vertical trace down (dx = 0, dy ≥ 0) | `JMP` at `80:DE69` |
| `80:E17A-E189` | data | row masks for the upward vertical trace | `80:E19D`, `80:E1C3` |
| `80:E18A-E207` | code | vertical trace up (dx = 0, dy < 0) | `JMP` at `80:DE66` |
| `80:E208-E230` | code | horizontal trace right (dy = 0, dx > 0) | `JMP` at `80:DE76` |
| `80:E231-E258` | code | horizontal trace left (dy = 0, dx < 0) | `JMP` at `80:DE73` |
| `80:E259-E283` | code | blocked exit of the quadrant and horizontal traces | `JMP` at `80:DECD`, `80:DF6A`, `80:E008`, `80:E0A5`, `80:E22E`, `80:E256` |

Reading the listing: the tracer decodes all of `80:DD35-E31F` without
overlap. It marks `80:E2AC`, `80:E2E1` and `80:E30E-E317` as 8-bit index;
on the in-map path they run with a 16-bit index after `REP #$10`
(`80:E2A4`, `80:E306`; census `mx=10`). No instruction length there
depends on X; the only effect is that `TAX` at `80:E316` copies 16 bits
(`B` included), which `SEP #$10` at `80:E317` cuts back to the low byte
before the index is used.

Notation here: `$84` means the 16-bit DP word `$84/$85`; `lo($84)` is
the byte at `$84`. `B` is the high byte of the 65816 accumulator (swapped
in with `XBA`); it survives 8-bit operations. Cell index `c = row·64 +
column` (16-bit, `row` may be negative or ≥ 64); `$82/$83` holds it, so
`$83 = c >> 8`. `rb` = a one-bit row mask (`1 << row`).

Callers:

| Call | Start `($88, $8A)` | End `($8C, $8E)` | After the call |
|------|--------------------|------------------|----------------|
| `80:C8A8` (segment loop) | node `$90` `+0/+2` (`80:C898-C89E`) | node `$90 + $10` `+0/+2` (`80:C8A0-C8A6`) | `REP #$30` (`80:C8AB`); carry clear → next segment (`80:C8AD`); carry set → `JSR 80:CC20`, which reads `$C0/$C2` (`80:CC73`, `80:CC7D`; via `80:D19E`: `80:D1A0`, `80:D1A7`, `80:D1CF`, `80:D1D7`, `80:D1EF`) |
| `80:D31F` (lure outline probe `80:D2FF`) | node 0 `$0500/$0502` (`80:D304-D312`) | node 0 + `80:DC35/DC37[angle & $FC]` (`80:D309-D318`); not called when `$8C ≥ $200` (`80:D31A-D31D`) | `REP #$30` (`80:D322`); carry set → return carry set with `$C0/$C2` (`80:D324`, `80:D370-D371`) |

Neither caller reads A, X, Y or the M/X widths the trace returns with.

Contract:

- In: `$88`, `$8A` = start pixel (x, y); `$8C`, `$8E` = end pixel. 16-bit
  two's complement px.
- Out: carry clear = no solid pixel on the path (`$C0/$C2` untouched);
  carry set = `($C0, $C2)` is the first solid pixel met going from start
  to end, both ends included, and `$82` is its cell index.
- X is never range-checked (only the early exit looks at Y): the start
  column is `($88 >> 3) & $3F`, and a column step changes only the low
  byte of `$82`, so a trace crossing x = 0 or x = `$200` continues in the
  opposite edge column of a neighbouring row: from column 63 to column 0
  of row + 1 (row − 3 when `row & 3 = 3`, the low byte wrapping `$FF →
  $00`), from column 0 to column 63 of row − 1 (row + 3 when
  `row & 3 = 0`). `$C0` is then reported from that cell (`0..$1FF`).
- Return widths: blocked → M = X = 16-bit (`80:E141`, `80:E1CE`,
  `80:E25D`); clear at `80:DDFD` → 16-bit; every other clear return →
  M = X = 8-bit (`80:DEAC`, `DEF4`, `DF48`, `DF91`, `DFE7`, `E02F`, `E083`,
  `E0CC`, `E13D`, `E1CA`, `E221`, `E248`).
- DP left behind (all paths except the early exit): `$84` = |dx| (its low
  byte minus 1 after a y-major quadrant trace, `DEC $84`), `$86` = |dy|,
  `$C8` = `o·2` (below, `$C9` = 0), `$82/$83` = the last cell visited
  (the blocking cell when blocked), `$80` = that cell's byte (quadrant and
  horizontal traces) or the start column (vertical traces), `$81` = 0
  after a blocked vertical trace, the last column mask after a clear one,
  otherwise what `80:E29E` stored (Cell masks), `$F8-$FF` = the column
  masks of the last cell `80:E29E` loaded (the blocking cell, or the start
  cell for vertical traces).

Set-up (`80:DDE9-DE78`):

```
REP #$30; D = 0                                             ; 80:DDE9-DDEE
if $8A >= $200 and $8E >= $200 (16-bit unsigned):           ; 80:DDEF-DDFB
    CLC; RTS                    ; both ends off the map's row range (or negative); 16-bit
o = 0                                                       ; 80:DDFF
$84 = $8C - $88; if bit 15: $84 = -$84, o += 1              ; 80:DE02-DE0E
$86 = $8E - $8A; if bit 15: $86 = -$86, o += 2              ; 80:DE10-DE1D
$C8 = o << 1   (16-bit store)                               ; 80:DE1F-DE21
$82 = (($88 >> 3) & $3F) | (($8A << 3) & $FFC0)            ; 80:DE23-DE35 (logical shifts; column
                                                            ;   wraps mod 64; row = floor(y/8) in 16 bits)
SEP #$30; JSR 80:E29E           ; masks of the start cell -> $F8-$FF   ; 80:DE37-DE39
ry = $8A & 7  (Y)                                           ; 80:DE3C-DE40
cx = $88 & 7  (X, 16-bit after REP #$30)                    ; 80:DE41-DE48
if $84 == 0:                                                ; 80:DE49-DE4B
    if $C8 & 4: JMP 80:E18A (vertical up)                   ; 80:DE5F-DE66
    else:       JMP 80:E0FF (vertical down; also start = end) ; 80:DE69
if $86 == 0:                                                ; 80:DE4D-DE4F
    if $C8 & 2: JMP 80:E231 (left)                          ; 80:DE6C-DE73
    else:       JMP 80:E208 (right)                         ; 80:DE76
A = cx; JMP (80:DE57 + $C8)                                 ; 80:DE51-DE54
```

`80:DE57` (4 words; it selects the quadrant, each routine then picks the
octant by `|dx| ≥ |dy|`):

| Entry | `o` | dx | dy | Routine |
|-------|-----|----|----|---------|
| `+0` | 0 | > 0 | > 0 | `80:DE79` |
| `+2` | 1 | < 0 | > 0 | `80:DF17` |
| `+4` | 2 | > 0 | < 0 | `80:DFB4` |
| `+6` | 3 | < 0 | < 0 | `80:E052` |

(dx = 0 and dy = 0 never reach the table; "dx < 0" means bit 15 of the
16-bit difference.)

Register use inside the traces (M = X = 8-bit):

- X = the pixel column as a DP index of its mask byte: rightward
  `X = $F8 + col`, tested with `BIT $00,X`; leftward `X = col + 1`,
  tested with `BIT $F7,X` (the same byte `$F8 + col`).
- A = `rb`, the current row's bit (`80:E320[ry]`); `BIT` tests
  `mask & rb`.
- B = the Bresenham error (8-bit), swapped with `rb` by `XBA`.
- Y = pixels left to test.
- `80:E29E` keeps Y and B; the loops save A (`PHA`/`PLA`) or reload it
  (`LDA #$01` / `#$80`), and save X (`PHX`/`PLX`) or reload it
  (`LDX #$F8` / `#$08`).

Quadrant routine, written once with `sx`, `sy` = ±1 (x-major branch
`80:DE86-DECD`, y-major branch `80:DED0-DF15` for +x +y; the mirror table
below gives the other three):

```
X = (sx > 0) ? ($F8 | cx) : cx + 1                          ; 80:DE79-DE7C (+x) / 80:DF17-DF18 (-x)
if $84 >= $86 (16-bit unsigned):                            ; 80:DE7D-DE83   x-major
    B  = lo($84) >> 1           ; LDA $83 (16-bit) LSR: high byte = $84 >> 1   ; 80:DE86-DE88
    rb = 80:E320[ry]                                        ; 80:DE8B
    Y  = lo($84) + 1  (8-bit)                               ; 80:DE8E-DE90
    loop:
        if mask_at(X) & rb: goto blocked                    ; 80:DEA5-DEA7
        Y -= 1; if Y == 0: CLC; RTS (8-bit)                 ; 80:DEA9-DEAD
        step_x                                              ; 80:DE93-DE94, 80:DEAE-DEB7
        B = B - lo($86)  (8-bit, SEC)                       ; 80:DE96-DE9A
        if borrow:
            B = B + lo($84)  (8-bit, carry clear)           ; 80:DE9C
            step_y                                          ; 80:DE9E-DEA0, 80:DEB9-DECB
else:                                                       ;                y-major
    B  = lo($86) >> 1           ; LDA $85 (16-bit) LSR      ; 80:DED0-DED2
    rb = 80:E320[ry]                                        ; 80:DED5
    Y  = lo($86) + 1  (8-bit)                               ; 80:DED8-DEDA
    lo($84) -= 1  (8-bit DEC; stays so on return)           ; 80:DEDB
    loop:
        if mask_at(X) & rb: goto blocked                    ; 80:DEED-DEEF
        Y -= 1; if Y == 0: CLC; RTS (8-bit)                 ; 80:DEF1-DEF5
        step_y                  ; leaves carry clear        ; 80:DEDF-DEE0, 80:DF02-DF15
        B = B - lo($84) - 1  (8-bit SBC, carry clear) = B - lo(|dx|)   ; 80:DEE2-DEE3
        if borrow:
            B = B + lo($86)  (8-bit, carry clear)           ; 80:DEE7
            step_x                                          ; 80:DEE9-DEEA, 80:DEF6-DF00

step_x, sx > 0:  X += 1 (8-bit); if X == 0:                 ; 80:DE93-DE94
                     lo($82) += 1  (8-bit INC, no carry into $83)   ; 80:DEAE
                     JSR 80:E29E; X = $F8                   ; 80:DEB0-DEB7
step_x, sx < 0:  X -= 1; if X == 0:                         ; 80:DF2F-DF30
                     lo($82) -= 1  (8-bit DEC, no borrow from $83)  ; 80:DF4A
                     JSR 80:E29E; X = 8                     ; 80:DF4C-DF53
step_y, sy > 0:  rb <<= 1 (ASL); if carry:                  ; 80:DE9F-DEA0
                     $82 += $40  (CLC; ADC #$40; INC $83 on carry = 16-bit add)  ; 80:DEB9-DEC2
                     JSR 80:E29E; rb = $01                  ; 80:DEC4-DECB
step_y, sy < 0:  rb >>= 1 (LSR); if carry:                  ; 80:DFDA-DFDB
                     $82 -= $40  (SEC; SBC #$40; DEC $83 on borrow = 16-bit subtract) ; 80:DFF4-DFFD
                     JSR 80:E29E; rb = $80                  ; 80:DFFF-E006

mask_at(X) = DP[X] (sx > 0) or DP[$F7 + X] (sx < 0)
```

In the y-major branch the carry is clear at `SBC $84` (`80:DEE3`): the
`ASL`/`LSR` that did not carry out clears it, and the row-step path ends
with `CLC` (`80:DF14` and mirrors). So the `SBC` subtracts
`lo($84) + 1`, which is why `$84` is decremented first. The `CLC` on the
column-step path (`80:DEFF` and mirrors) has no effect: the next `ASL`
sets the carry again. In the x-major branch `SBC $86` has its own `SEC`
(`80:DE97`).

Blocked exit (`80:E259-E283`; the leftward routines first `DEX`,
`80:DF69`, `80:E0A4`, `80:E255`, so `X & 7` is the column in all of them):

```
row = 80:E328[rb]                                           ; 80:E259-E25A (TAY; LDA $E328,Y)
REP #$30
$C2 = (($82 & $FFC0) >> 3) | row     (16-bit, logical shift) ; 80:E25F-E26E
$C0 = (($82 & $003F) << 3) | (X & 7)                        ; 80:E270-E280
SEC; RTS (16-bit)                                           ; 80:E282-E283
```

The four quadrant routines are the same code apart from these
instructions (instruction diff of `80:DE79-DF16`, `80:DF17-DFB3`,
`80:DFB4-E051`, `80:E052-E0EE`; everything else, including both octant
branches, the error update and the counters, is identical except branch
offsets):

| Routine | column start | column test | column step | column cell change | row step | row cell change | new `rb` | before `80:E259` |
|---------|--------------|-------------|-------------|--------------------|----------|-----------------|----------|------------------|
| `80:DE79` +x +y | `ORA #$F8` | `BIT $00,X` | `INX` | `INC $82`, `LDX #$F8` | `ASL` | `+$40` | `$01` | — |
| `80:DF17` −x +y | `INC` | `BIT $F7,X` | `DEX` | `DEC $82`, `LDX #$08` | `ASL` | `+$40` | `$01` | `DEX` |
| `80:DFB4` +x −y | `ORA #$F8` | `BIT $00,X` | `INX` | `INC $82`, `LDX #$F8` | `LSR` | `−$40` | `$80` | — |
| `80:E052` −x −y | `INC` | `BIT $F7,X` | `DEX` | `DEC $82`, `LDX #$08` | `LSR` | `−$40` | `$80` | `DEX` |

The major axis is x in every routine's first branch and y in its second;
the mirror never swaps the axes, only the step signs. The mask tables are
the same for all four (`81:9908` columns, `80:E320` row bits).

Pixels tested: with `M` = |major|, `m` = |minor| (both below 256), the
k-th tested pixel (k = 0..M) is the start moved k along the major axis
and `j(k) = max(0, ceil((k·m − floor(M/2)) / M))` along the minor axis
(signs `sx`, `sy`); `j(M) = m`, so the last pixel is the end point. (This
closed form was checked against the loop above for every
`1 ≤ M ≤ 255`, `0 ≤ m ≤ M`.) With a magnitude of 256 or more only its
low byte counts: `lo(M) + 1` pixels are tested (256 when `lo(M) = $FF`),
with the 8-bit error above.

Horizontal traces (`80:E208` right, `80:E231` left) are the x-major loop
with no row step (B is 0 here and unused):

```
X = right ? ($F8 | cx) : cx + 1                             ; 80:E208-E20C / 80:E231-E233
rb = 80:E320[ry]; Y = lo($84) + 1                           ; 80:E20F-E214 / 80:E236-E23B
loop:
    if mask_at(X) & rb: [left: DEX] goto 80:E259            ; 80:E21A-E21C / 80:E241-E243, E255-E256
    Y -= 1; if Y == 0: CLC; RTS (8-bit)                     ; 80:E21E-E222 / 80:E245-E249
    step_x                                                  ; 80:E217-E218, E223-E22C / 80:E23E-E23F, E24A-E253
```

Vertical trace down (`80:E0FF`, dx = 0, dy ≥ 0, including start = end):

```
SEP #$30; $80 = cx  (8-bit STX)                             ; 80:E0FF-E101
$81 = DP[$F8 + cx]       ; start cell's column mask          ; 80:E103-E105
t = (ry + lo($86)) & $FF                  (CLC; ADC $86)    ; 80:E107-E10A
Y = (t - 7) & $FF; C = (t >= 7)           (SEC; SBC #7)     ; 80:E10C-E10F
m = 80:E0EF[ry]          ; rows ry..7                        ; 80:E110
if t < 7: goto last      ; the end is in the start cell      ; 80:E113
if m & $81: goto blocked(m & $81)                           ; 80:E115-E117
loop:
    $82 += $40  (16-bit)                                    ; 80:E11F-E128
    JSR 80:E300          ; $81 = column $80's mask of the new cell ; 80:E12A
    C = (Y >= 8); Y = (Y - 8) & $FF                         ; 80:E12D-E131
    if C: if $81 != 0: goto blocked($81); goto loop         ; 80:E132, 80:E11B-E11D
    m = $FF                                                 ; 80:E134
last:
    m &= 80:DFFF[Y]      ; Y = $F8..$FF reads 80:E0F7..E0FE: rows 0..Y-$F9 ; 80:E136
    m &= $81                                                ; 80:E139
    if m: goto blocked(m); CLC; RTS (8-bit)                 ; 80:E13B-E13E
blocked(m):                                                 ; 80:E13F-E179
    $81 = 0; REP #$30; Y = m                                ; 80:E13F-E143
    l = index of the lowest set bit of m (bits 0-6 tested, else 7)  ; 80:E14D-E169
    $C2 = (($82 & $FFC0) >> 3) + l                          ; 80:E144-E16A
    $C0 = (($82 & $3F) << 3) | $80    (16-bit ORA of $80/$81, $81 = 0)  ; 80:E16C-E176
    SEC; RTS (16-bit)                                       ; 80:E178-E179
```

Vertical trace up (`80:E18A`, dx = 0, dy < 0) differs only in:

```
t = ((ry ^ 7) + lo($86)) & $FF            (EOR #7 first)    ; 80:E192-E19A
m = 80:E17A[ry]          ; start-cell rows (Tables)          ; 80:E19D
loop: $82 -= $40  (SEC; SBC #$40; DEC $83 on borrow)        ; 80:E1AC-E1B5
last: m &= 80:E08A[Y]    ; Y = $F8..$FF reads 80:E182..E189 ; 80:E1C3
blocked(m):                                                 ; 80:E1CC-E207
    $81 = 0; REP #$30; Y = m                                ; 80:E1CC-E1D0
    h = index of the highest set bit of m (bits 7-1 tested, else 0) ; 80:E1DA-E1F7 (XBA; ASL ...)
    $C2 = (($82 | $3F) >> 3) - (7 - h) = (($82 & $FFC0) >> 3) + h   ; 80:E1D1-E1F8
    $C0 = (($82 & $3F) << 3) | $80;  SEC; RTS (16-bit)      ; 80:E1FA-E207
```

(The up-blocked `X` starts at the cell's bottom pixel `($82 | $3F) >> 3`
and counts down; `B` is 0 on all vertical paths — `$C8` was loaded as a
word with `$C9 = 0` at `80:DE5F` — so `TAY` copies `m` alone.)

The vertical traces test the pixels from `ry` to the end row, both
included (the first cell from `80:E0EF`/`80:E17A`, the last from the
second half of each table, the cells between whole), apart from the two
`80:E17A` bytes below; the blocking pixel is the first one met (topmost
going down, bottommost going up). When the end pixel is the last row of
its cell in the direction of travel (row 7 going down, row 0 going up),
the loop still moves `$82` into the next cell and loads its mask into
`$81` before the zero mask (`80:E0F7` / `80:E182`, `Y = $F8`) ends the
trace clear; this changes only the DP left behind.

`80:E17A[5]` and `[6]` break the `(2 << ry) − 1` pattern of the other six
entries (Tables), so an upward vertical trace starting at pixel row 5 of
a cell does not test row 3 of that cell, and one starting at row 6 does
not test rows 2 and 3 (start pixel row included in both). With the
`81:9908` shapes this changes the result for column masks `$0F` (shape
12; shape 20 columns 6-7; shape 23 columns 0-1) and, from start row 6
only, `$07` (shape 13; shape 20 columns 4-5; shape 23 columns 2-3): the
blocking pixel is reported 1-2 rows higher (`$C2` smaller), or the trace
returns clear when it ends inside its start cell at row 3 (start row 5)
or row 2-3 (start row 6) (`tools/physcheck/trace_e17a.py`). A port uses
the ROM bytes.

#### Cell masks `80:E29E` and `80:E300`

Code: `80:E29E-E2E0` with its out-of-map rows at `80:E284-E29D` (`BCS`
at `80:E2A2`); `80:E300-E31F` with its empty-shape return and out-of-map
rows at `80:E2E1-E2FF` (`BEQ` at `80:E310`, `BCS` at `80:E304`). Both
read the cell byte `v` of cell index `$82/$83` with M = X = 8-bit on
entry; `CMP #$10` on `$83` and the N flag of that compare (kept by
`SEP #$30`, `BMI` at `80:E286` / `80:E2E8`) choose the source:

| `$83` | Rows | `v` | Evidence |
|-------|------|-----|----------|
| `$00-$0F` | 0..63 | `$7E:4100 + $82` (16-bit X) | `80:E2A4-E2AA`, `80:E306-E30C` |
| `$10-$8F` | 64..575 | `$7E:5100 + ($82 & $3F)` (row 64's copy) | `80:E284-E291`, `80:E2E6-E2F3` |
| `$90-$FF` | −448..−1 | `$7E:40C0 + ($82 & $3F)` (row −1) | `80:E293-E29C`, `80:E2F5-E2FE` |

So rows −448..−1 read row −1's bytes and rows 64..575 read row 64's (the
edge copies of §4); rows −4..−2 at `$7E:4000-40BF` are not read here
(unlike `81:8800`, §4). The reported `$C2` still comes from `$82` itself,
so a blocking pixel in a negative row is reported as
`(($82 & $FFC0) >> 3) + row` with a logical shift (row −1 → `$1FF8 +
row`), not as a negative Y.

`80:E29E` — 8 masks of the cell:

```
v = cell byte                                               ; 80:E29E-E2AA, 80:E284-E29C
REP #$30; 16-bit STA $80        ; $80 = v, $81 = B (caller's high byte)  ; 80:E2AC-E2AE
if v & $F8:                                                 ; 80:E2B0-E2B3
    $F8-$FF = 81:9908[(v & $F8) + 0..7]   (four 16-bit copies)  ; 80:E2B5-E2CF
    LDA $80 (16-bit: A = v, B restored)                     ; 80:E2D1
else:
    $F8-$FF = 0  (A untouched = v)                          ; 80:E2D6-E2DC
SEP #$30; RTS                                               ; 80:E2D3-E2D5, 80:E2DE-E2E0
```

Out: `$F8 + col` = `mask(v, col)`; A = `v`, B and Y unchanged, X
clobbered, M = X = 8-bit. `$81` = the B the caller had: `$83` for the
first call (`80:DE39`, A held `($8A << 3) & $FFC0`); the error term for
the x-major steps and the y-major row steps; `rb` for the y-major column
steps (`80:DEF9`, `80:DF96`, `80:E034`, `80:E0D1`); 0 in the horizontal
traces (`TXA` of an 8-bit-range X then `ORA #$F8` / `INC` in 16-bit,
`80:E208-E20B`, `80:E231-E232`).

Callers (19, all inside `80:DDE9`): `80:DE39` (start cell); column steps
`80:DEB1`, `80:DEF9`, `80:DF4D`, `80:DF96`, `80:DFEC`, `80:E034`,
`80:E088`, `80:E0D1`, `80:E226`, `80:E24D`; row steps `80:DEC5`,
`80:DF0E`, `80:DF61`, `80:DFAB`, `80:E000`, `80:E049`, `80:E09C`,
`80:E0E6`. They rely on Y (pixel counter) and B (error) being kept and
on `$F8-$FF`.

`80:E300` — one mask, for the vertical traces:

```
v = cell byte                                               ; 80:E300-E30C, 80:E2E6-E2FE
if v & $F8 == 0: SEP #$30; $81 = 0; RTS   (A = v)           ; 80:E30E-E310, 80:E2E1-E2E5
X = (v & $F8) | $80; SEP #$10                               ; 80:E312-E317
$81 = 81:9908[X]  (A = $81); RTS                            ; 80:E319-E31F
```

In: `$80` = pixel column 0-7 (`80:E101`, `80:E18C`). Out: `$81`; Y
unchanged (the callers `80:E12A`, `80:E1B7` keep their row counter in Y);
X clobbered; M = X = 8-bit.

#### Node flags as the solver uses them

| Bit | Meaning | Written | Read |
|-----|---------|---------|------|
| 15 | corner | set on every inserted node (`$C4 \| $C000`, `80:C8D5-C8DA`), kept by the split (`80:C90D-C91A`); cleared on the cut node (`AND #$783F`, `80:CB8E-CB96`); never set on node 0 (below); `80:C063-C069` and `80:C1CA-C1D3` clear it when a corner becomes node 1 | `80:C88E-C896`, `80:C955-C957`, `80:CB06-CB10`, `80:D6F4-D6F8` |
| 14 | moved this solve | hand moved (`80:C876-C882`); insert (`80:C8D7`); split: set on node p+1, cleared on node p (`80:C90D-C91A`); cut (`80:CB93`); every change in the corner maintenance, including a moving-floor move that is undone, and the node that takes a removed node's place (`80:D746-D752`, `80:D7F6-D802`, `80:D8DF-D8E4`, `80:D94F-D954`, `80:D844-D846`, `80:D996-D998`); node 1 placed by STORE (`80:DC2B-DC31`); node 0 by the lure part (`80:D3DC-D3E2`, undone `80:D416-D41C`; `80:D6E4-D6E7`). Cleared by the copy-back (`80:CAA7-CAAC`, `80:CAB9-CABE`; node 0 `80:CAE4-CAEA`) | `80:C959-C961`, `80:CA53-CA5C`, `80:CB12-CB19` |
| 13 | winding side w | `$C4` bit 13 (`80:CC20-CC35`, from bits 5-4 of the end node or from `80:D19E`); copied by the split (`80:C90D-C915`) | unwrap (`80:C9E1-C9E8`), side index (`80:CB3C-CB47`), split rotation (`80:C91C-C91F`); on removal, bit 4 of the replacement (`80:D83B-D842`, `80:D98D-D994`) |
| 12 | node beside its pivot on the X axis (1) or the Y axis (0) | `$C4` = 1 when `80:D156[$D4] ≠ 0` (`80:CFD6-CFE7`), flipped by the alternate placement (`80:D0E4-D0E9`) and on the new node of a split (`EOR #$5000`, `80:C912`) | side index (`80:CB3C-CB47`); moving-floor step: set → the move is always kept, clear → undone when the corner is level with its pivot and `v > 0` (`80:D8E6-D8F3`, pair `80:D754-D774`) |
| 10-8 | kind of the pivot's cell | `$C4` (`80:CF96-CFA6`); rewritten while the pivot is solid (`80:D896-D8AF`, `80:D9E7-D9F7`); cleared on the cut node (`80:CB90`) | cutter test of the new corner (`$C5 & 7`, `80:C8B2-C8C0`); moving-floor step (`80:D711-D71B`, `80:D8B4-D8BE`) |
| 7 | primary placement kept | `$C4 \| $0080` (`80:D10B-D113`) | split test: only `.f & $80C0 = $8080` may split (`80:CB06-CB10`) |
| 7-6 = `$C0` | with bit 15: nodes j and j+1 share one pivot | node i, by the corner finder, when the alternate placement's pivot is node i's own (`80:D0EB-D101`); node p by the split (`80:C917-C91A`). `00` on an alternate placement (`80:D103-D108`) and on a split's new node (`AND #$BF3F`, `80:C90F`). Bit 6 cleared again when the second node is removed (`80:C9F6-C9FB`) | not traced (`80:C88E-C896`), length 1 (`80:CA5E-CA6D`), the next node tested with KEEP? (`80:C963-C971`); moved, pushed and removed as a pair by node j's kind and pivot (`80:D6FB-D704`, `80:D709-D8B1`) |
| 5-4 | winding hint left by a removed corner | on the node that takes the removed node's slot: REMOVE1 bit 5 = 1, bit 4 = the removed corner's bit 13 (`80:D99B-D9A3`); REMOVE2 bit 5 = 0, bit 4 = 1 (`80:D849-D851`; the `$0010` OR makes its copy of bit 13 redundant). Cleared on nodes 1..n+1 by the copy-back (`AND #$BFCF`, `80:CAA9`, `80:CABB`) | `80:CC20-CC32` on the segment's end node: bit 5 set → w = bit 4 instead of the cross product |

**Node 0's flags** (`$0508`): low byte = lure angle in 4-steps; bits
10-8 = kind of the hook cell (`80:D50F-D51E`); bit 14 = moved (lure
part); bit 12 toggled by the lure part (`$0508 ^= $1000`, `80:D62C-D63F`,
`80:D69A-D6AA`) and cleared only by the cast's word store (`80:BF73`) and
the line reset (`80:C83A-C846`). **Nothing reads it.** Every read of
`$0508`/`$0509` in the full listing (all actor and object handlers
included) masks it out: `& $FF`, `& $FC`, `(+ $90) & $E0`
(`80:C1E9-C1F0`), `& 7` of `$0509`, the 8-bit reads of `80:DAE0-DB6B`,
or a read-modify-write that keeps it
(`80:C03E`, `80:C406`, `80:C430`, `80:C4C2`, `80:CAE7`, `80:D3DF`,
`80:D419`, `80:D519`, `80:D6E7`); `82:9A0E` loads `$0508,X` and
overwrites A at once. The indexed node-flag reads that can reach node 0
test other bits: `80:D6F4` (bit 15), `80:D6FB` (`$FFF8,X` with node 1:
`& $80C0`), and, after a cut at segment 1, `80:CB08` (`& $80C0`),
`80:CB12`/`80:CA55` (`& $4000`), `80:C955` (bit 15), `80:CA5E` (`&
$80C0`); `81:E45C` (a `$0A00` handler walking the nodes from `$0500`)
tests bit 15. The line sprites (`80:B6E5`) stop at node 1 (`80:B742`),
and `80:B77A` keeps `$0508 & $FC`. Bit 15 and bits 1-0 of `$0508` are
always 0 once a line has been cast:

- The cast stores `Y·8 ^ $80` with `Y = 4d` (`80:BF6C-BF73`), a multiple
  of `$20` below `$100`.
- Three writers store only the low byte: `80:BFFF-C004` and
  `80:DB00-DB03` AND it with `$FC`. `80:DC1A-DC1C` stores A, which is
  either ANDed with `$FC`/`$80FC` (`80:DA2F`, `80:DBA5`, `80:DBF5`,
  `80:DC0D`) or is `$0508`'s own low byte (`80:DB6B` → `80:DBE2`).
- Every other writer changes only bits 8-14: `80:C043`, `80:C409`,
  `80:C433`, `80:C4C5`, `80:CAEA`, `80:D3E2`, `80:D41C`, `80:D51E`,
  `80:D63C`, `80:D6AA`, `80:D6E7`. `80:C043` also clears bit 15.

#### Census coverage and checks

**Census.** `tools/um_widths.txt` (address runs with their widths) came
from the first-3000-frame census `ref/exec_mx.txt` when this was written
(it has since been regenerated from a longer census); that census among
others never ran `80:CD45-CD88`, `80:CE36-CE77`, `80:D0D2-D10A`, the split with
bit 13 clear `80:C937-C949`, the remove's copy loop `80:CA08-CA27`, the
unwrap's negations `80:C9C4-C9C8`, `80:C9D8-C9DB` and `80:CB5B`,
`80:CB6D`. In the 24000-frame census (`ref/census-24k/exec_mx.txt`) every
instruction of `80:C829-80:E31F` ran except the following, which are
transcribed from the code only:

- top level and segment loop: the `RTS` for a line that is not out
  (`80:C84A`), the aborts `80:C847`, `80:C8C8`, `80:C8F8`, the cut
  (`80:C8C0`, `80:CB82-CBC8`), the negations of `b.y` (`80:C990-C994`)
  and `a.y` (`80:C9B5-C9B9`) in the unwrap, and the insert's shift loop
  `80:CBF3-CC18` (every insert in the census was into the last segment,
  `p` = node n);
- lure part: all but `80:D391-D3BB`, `80:D41F-D429`, `80:D49F-D4A9`,
  `80:D50F-D529` and `80:D584`, i.e. never the moving floor
  `80:D3BD-D41C`, the push-out `80:D42B-D49D`, the hook search and LOST
  `80:D4AB-D50D`, the conveyor `80:D52B-D581`, OFFMAP, the handlers and
  SIDE `80:D587-D6E7`;
- corner maintenance: the moving-floor steps `80:D718-D794`,
  `80:D8BB-D903`, the push-outs `80:D7B2-D809`, `80:D914-D95B`, the
  removals `80:D819-D893`, `80:D96B-D9E5`;
- lure orientation: SEARCH `80:DA19-DA3F`, NODE1_OUT's push
  `80:DA54-DAD0`, TURN45's ±`$20` turns `80:DAEF-DAFF`, the blocked
  start and cut `80:DB75-DBDA`;
- corner finder: the bit-5 winding `80:CC29-CC2B`, `dy < 0` in step 2
  (`80:CC53-CC58`) and step 6 (`80:D01D-D025`), `dy = 0`
  (`80:D029-D02A`), the re-walk `80:D03C-D08F`, the alternate placement
  from walks 0, 2, 4 (`80:D0B7`, `80:D0C0`, `80:D0C9`; it ran from walk
  6), the pivot match `80:D0F3-D101`; in the walks every horizontal move
  (`80:CD1E-CD27`, `80:CD8A-CD93`, `80:CE10-CE1B`, `80:CE79-CE84`) and
  the upward moves (`80:CD63-CD7C`, `80:CE54-CE6B`); the slope stubs and
  routines (`80:CCA1-CCD8`, `80:CD38-CD42`, `80:CD95-CDCC`,
  `80:CE29-CE33`, `80:CE86-CEFC`, `80:CF0D-CF83`);
- `80:D19E`: the row clamp `80:D1AE-D1B2`, the shape-0 path `80:D1D7`,
  the negations of `a1` (`80:D1E7-D1EB`) and `b2` (`80:D226-D22A`);
  `80:D2FF`: the off-map exit `80:D372-D37C`;
- `80:DD35-DDE8` entirely; in the trace the early exit `80:DDF6-DDFE`,
  the blocked exits `80:E008`, `80:E0A4-E0A5`, `80:E13F-E179`,
  `80:E1CC-E207`, `80:E22E`, `80:E255-E256`, the `DEC $83` of a row step
  up in the −x −y y-major branch (`80:E0E1`), the loop step
  `80:E1A8-E1AA`, and the out-of-map rows `80:E293-E29C`,
  `80:E2E6-E2FE`.

No emulator run has exercised those paths.

**Trace and cross product against the ROM code.** Checker
`tools/physcheck/trace_check.py` (with `tools/physcheck/m65.py`, a
minimal 65816 interpreter over a synthetic WRAM and the ROM image read at
run time, and `tools/physcheck/trace_model.py`, a Python transcription of
the pseudo-code above; `trace_check.py 20000 1 LISTING` gives the table,
re-run from the repository with the same results):

| Claim | Result |
|-------|--------|
| `80:DDE9` = Segment trace | 20 000 random segments (random maps incl. markers and the edge rows, ends inside and outside the map, lengths up to ±330): carry, return M/X, D, `$80-$8F`, `$C0-$C9`, `$F8-$FF` equal in all |
| `80:DD35` = Cross product `80:DD35` | 5 000 random cases incl. `$C0/$C2` ≥ `$200` and negative: A, `$80-$8F`, `$C0-$C9` equal in all |
| Coverage | every instruction start of `80:DD35-E31F` in the listing (825) executed |
| Pixel sequence closed form | `tools/physcheck/trace_closed_form.py`, all `1 ≤ M ≤ 255`, `0 ≤ m ≤ M`: no difference |
| Edge cases on the ROM code (`tools/physcheck/trace_edges.py`) | right edge from row 5 → blocked in row 6 column 0, from row 7 → row 4 column 0; left edge from row 4 → row 7 column 63; shape 12 traced up from pixel row 5: clear for dy = −2 (row 3 solid), blocked at row 2 for dy = −3; from row 6: clear for dy = −3, −4, blocked at row 1 for dy = −6; a single point at pixel row 7 leaves `$82` one row down |

**Lure orientation against the attract demo** (`ref/phys/nodes.txt`,
field `$27`; `tools/physcheck/lure_orientation_check.py ref/phys`):

- `node1 − node0 = 80:DC35[$0508 & $FC]` on **345 of 346** logged frames.
  The miss is frame 2596: node 0 moved 3 px diagonally while node 1 and
  `$0602` did not, corrected on 2597. It is a lag frame: in the same run
  (`ref/re-physics/main/frames.txt`, written by `mesen/line_pull_check.lua`)
  the snapshot of 2596 was taken with the CPU at `80:D363`, inside the
  probe `80:D2FF`, and `$0250` did not advance on 2597. The flying step
  loop had already moved node 0 three diagonal pixels (`80:C29C-C2CB`,
  `$0608 = $A007`), while node 1 is placed only by the STORE after the
  probes (`80:DC21-DC28`) and `$0602` by the copy-back (`80:CAD5`).
- **TURN3 rule**, assuming `80:D2FF` never blocks: 303 of 314
  flying/hooked frames with unchanged n match. In the other 11 the angle
  stays put. Three are lag snapshots taken before that frame's solve ran
  or of a frame that did not solve (same `frames.txt`): 2350 (CPU at
  `81:8BEA`, `$0250` unchanged on 2351), 2415 (the rest of 2414's frame,
  whose snapshot stopped at `80:CAB0` after the STORE; no solve of its own)
  and 2463 (CPU at `80:B3A5`, before the line update). The 8 hooked frames
  2375-2382 are blocked turns (`mesen/turn3_probe.lua`, frames 2340-2600,
  `ref/re-physics3/turn3/turn3.txt`): the lure is hooked at pixel (`$F8`,
  `$11D`) on the right face of a wall of full cells (columns 29-30), t
  moves from `$44` to `$50` as the player swings, and each frame the start
  `a = $40` passes `80:D2FF` (unblocked start, `80:DB73` → `80:DBDB`), the
  jump to `a + 4s` and every step back to `$44` are blocked at x = `$F7`
  (inside the wall), and the step back to `$40` passes, so STORE keeps
  `$40`. No blocked start, escape or cut occurred in those frames. (That
  run's lag frames differ from `ref/phys`'s after frame 2349, e.g. its
  2463 is not a lag frame; the hooked frames line up.) These frames confirm
  the direction convention: `node0 → node2`, and `dir = $8000` turns by
  −4s.
- **TURN45 on retract frames**, with `$86` recomputed from last frame's
  node 1 − node 2 (`80:C1A6-C1DF`): **14 of 14**, all in the snap range.
  Release frames (the solve ran while still hooked, `80:C378`) and frames
  where `80:C0FA-C165` dropped a node were excluded.

#### Direct-page cells

| Cell | Part | Meaning | Evidence |
|------|------|---------|----------|
| `$80` | top level | hand Δx `N[n+1].x − N[n+1].px`, read on one path of the lure part | `80:C86F`, `80:D53B` |
| `$80` | lure part | push step `s`; push side 2/6; cell word saved by the hook search; kind `<< 8`; handler `e.y` | `80:D450`, `80:D490`, `80:D4B8`, `80:D4DE`, `80:D514`, `80:D5CA` |
| `$80` | corner maintenance | push step ±1 (0 = not chosen yet); copy bound `$0600 + $0501`; kind `<< 8` | `80:D796`/`80:D905`, `80:D7DB`/`80:D93D`, `80:D829`/`80:D97B`, `80:D89B`/`80:D9EC` |
| `$80` | lure orientation | NODE1_OUT `\|py\|`, then `sx`; TURN3 target `t`, then `cs`, then the angle at FREE | `80:DA85`, `80:DA92`, `80:DAB4`, `80:DB40`, `80:DB87`, `80:DBDB` |
| `$80` | segment loop | `\|u\|` of the unwrap multiply; node-n address in the remove; split/keep dx | `80:C986`, `80:C9BA`, `80:CA04`, `80:CB20`, `80:CAFB` |
| `$80` | corner finder | `\|dx\|`, row·64, kind `<< 8`, bit-12 value, sector distance, dx; low byte = expected slope shape in `80:CE86`/`80:CF0D`; Y in `80:CCA1`/`80:CD95` | `80:CC4A`, `80:D017`, `80:CC7B`, `80:CF9D`, `80:CFDE`, `80:D064`, `80:D099`, `80:CE9E`, `80:CF25`, `80:CCBC`, `80:CDB0` |
| `$80` | `80:D19E`, `80:DD35` | map column, then the first product | `80:D1A5`, `80:D20B`, `80:DD4B`, `80:DDB2` |
| `$80` | segment trace | byte of the last cell `80:E29E` loaded, `$81` = the accumulator's high byte at that call; vertical traces: pixel column 0-7, `$81` = that column's mask (0 after a blocked vertical trace) | `80:E2AE`, `80:E101-E105`, `80:E13F`, `80:E1CC` |
| `$82` | lure part | handler `−e.x` | `80:D5BB` |
| `$82` | corner maintenance | the removed corner's bit 13 as `$0010` | `80:D842`/`80:D994` |
| `$82` | lure orientation | NODE1_OUT `sy` | `80:DAA2`, `80:DAB6` |
| `$82` | segment loop | split/keep dy | `80:CB27`, `80:CB02` |
| `$82` | corner finder | slope row step `±$40`; dy; `80:D196[Y]` (never read) | `80:CCA1`, `80:CD95`, `80:CFF0`, `80:D0A0`, `80:D042-D048` |
| `$82` | segment trace | cell index `row·64 + column` (the blocking cell when blocked) | `80:DE2B-DE35`, `80:DEAE`, `80:DEC2`, `80:E128` |
| `$84` | segment loop | first unwrap product; side-test bit-3 parity | `80:C9A8`, `80:CB3A` |
| `$84` | segment trace | \|dx\| (low byte − 1 after a y-major quadrant trace) | `80:DE0E`, `80:DEDB` |
| `$86` | solver input | bit 15: the lure part runs in the `$8000` state, SEARCH runs; TURN45's target. Set by the callers to `$FFFF` (re-hook) or the angle (retracting) | `80:D3AE`, `80:DA15`, `80:DAD2`, `80:C06F`, `80:C1DF` |
| `$86` | lure part | lure angle·4 `^ $200` after LOST / OFFMAP | `80:D50B`, `80:D59E` |
| `$86` | segment trace | \|dy\|, also left by every `80:D2FF` whose trace passes the early exit | `80:DE1D` |
| `$88`/`$8A`, `$8C`/`$8E` | segment loop, `80:D2FF` | start and end pixel for `80:DDE9` | `80:C898-C8A6`, `80:D304-D318` |
| `$8C`/`$8E` | lure orientation | → node 1 in STORE (the last `80:D2FF` end point) | `80:DC21-DC28` |
| `$90` | segment loop | address of node i | `80:C88A`, `80:CA89`, `80:C9F4`, `80:CBC2` |
| `$90` | corner finder, `80:D19E` | node i (input) | `80:CC20`, `80:D1DB` |
| `$90` | corner maintenance | node address | `80:D6F1`, `80:D70E` |
| `$90` | lure orientation | `$0510` for `80:D19E` | `80:DA57` |
| `$C0`/`$C2` | lure part | conveyor candidate `H`, then `H − e` | `80:D5F3`, `80:D663` |
| `$C0`/`$C2` | segment trace | first solid pixel (out, carry set) | `80:E25F-E280`, `80:E144-E176`, `80:E1D1-E204` |
| `$C0`/`$C2` | corner finder | walk start pixel (from the trace; the corner pixel on a re-walk) | `80:CC73`, `80:D07D-D083` |
| `$C0`/`$C2` | `80:D2FF` | probe pixel, or the probe end when `$8C ≥ $200` | `80:D33F`, `80:D364`, `80:D372-D378` |
| `$C0`/`$C2` | lure orientation | node 1 for `81:8800`/`80:D19E`; the blocking pixel from `80:D2FF` for `81:88A6`/`80:DD35` | `80:DA47-DA49`, `80:DB77-DB79`, `80:DBB5-DBB7` |
| `$C4`/`$C6` | lure part | `H − 2e` | `80:D671` |
| `$C4` | corner finder | flags for the new node (out) | `80:CC35`, `80:C8D5` |
| `$C4` | `80:D19E`, `80:DD35` | pixel Y less the vertical motion of its cell's kind | `80:D1D9`, `80:DD7F` |
| `$C8` | corner finder | row of the corner inside its cell (0-7, `$C9` = 0) | `80:CC8F`, `80:CD14` |
| `$C8` | segment trace | `2·o`: bit 1 = dx < 0, bit 2 = dy < 0 | `80:DE1F-DE21` |
| `$D0` | corner finder | direction sector code | `80:CC5F`, `80:D085` |
| `$D2` | corner finder | walk index 0/2/4/6 | `80:CC71` |
| `$D4` | corner finder | placement index w·8 + walk | `80:CFC4` |
| `$D8`/`$DA` | corner finder | corner pixel (pivot), out; the new node's `.cx/.cy` | `80:CF94`, `80:CFB5`, `80:C8DC-C8E2` |
| `$DC`/`$DE` | corner finder | new node position, out; also the cut point | `80:CFCC`, `80:CFD4`, `80:D0DA`, `80:D0E2`, `80:C8E4-C8EA`, `80:CB86-CB8C` |
| `$F8-$FF` | segment trace | the 8 column masks (`81:9908`) of cell `$82`; overwrites the player's pad copies `$F8-$FF` (the line update `80:BEA2` runs after the player update `80:972F`, `80:877B-87D2`) | `80:E2B5-E2CF`, `80:E2D6-E2DC` |

Outside the direct page: `$062E` (budget, Top level); TURN3 keeps `s`
and `cell0` on the stack (Lure orientation).

#### Tables

| Table | Size | Index | Values | Read at |
|-------|------|-------|--------|---------|
| `80:CB4B` | 8 words | bit 13·4 + bit 12·2 + `$84` | `CB64 CB77 CB77 CB5B CB5B CB6D CB6D CB64` (carry conditions in Split and keep tests) | `80:CB48` |
| `80:CC99` | 4 words | `$D2` | walk entries `CCDB CD45 CDCF CE36` | `80:CC96` |
| `80:D116` | 32 bytes | shape | top solid row for walks 2/6, 0 = test the cell above: 0 (shape 0), `7 6 5 4 3 2 1` (1-7), 0 (8-15), 4 (16), 0 (17-18), 4 (19), 0 (20-31) | `80:CD56`, `80:CE47` |
| `80:D136` | 32 bytes | shape | bottom solid row for walks 0/4, `$87` = test the cell below: 0 (0), `$87` (1-8), `6 5 4 3 2 1 0` (9-15), `$87` (16-19), 3 (20), `$87` (21-22), 3 (23), 0 (24-31) | `80:CCEC`, `80:CDE0` |
| `80:D156-D185` | 24 words | `$D4` (below) | placement offsets | `80:CFC6-CFD6`, `80:D0D2-D0E2` |
| `80:D186` | 8 words | `w·8 + 4·sx + 2·sy` | walk index `2 6 0 4 4 0 6 2` | `80:CC6E` |
| `80:D196` | 8 bytes | sector code | clockwise sector number `0 1 7 6 3 2 4 5` (code 0 = +x+y shallow → 0, 1 → 1, 5 (−x+y steep) → 2, 4 → 3, 6 → 4, 7 → 5, 3 → 6, 2 → 7) | `80:D04B-D075` |
| `80:D23F` | 192 bytes | `shape·8 + row` | `ROWS`: solid pixels of the row, bit 7 = column 0; identical to `81:99C8` for shapes 0-23 (checked byte for byte) | wall walks, slope routines |
| `80:CEFD`, `80:CF05`, `80:CF84`, `80:CF8C` | 8 bytes each | expected shape & 7 | slope chain ends (below) | `80:CE86`, `80:CF0D` |
| `80:D0A7` | 4 words | `$D2` | side tests `D0AF D0B9 D0C2 D0CB` | `80:D0A4` |
| `80:D37D` | 5 word pairs | quadrant·4 | probe offsets `(1,0) (0,1) (−1,0) (0,−1) (1,0)` | `80:D331-D366` |
| `80:D56C` | 4 words | `d` = 0, 2, 4, 6 | X step of side d: `+1, 0, −1, 0` | `80:D544-D553` |
| `80:D574` | 4 words | `d` | Y step of side d: `0, +1, 0, −1` | `80:D544-D553` |
| `80:D5A3` | 4 words | `d` | conveyor handlers `D5AB D5BF D5D0 D5E1` | `80:D581` |
| `80:DC35` | 256 bytes | angle `& $FC` | lure offset (dx, dy), below | `80:D30A`, `80:D315`, `80:DB10`, `80:DB1A` |
| `80:DE57` | 4 words | `$C8` = 2·o | quadrant routines `DE79 DF17 DFB4 E052` | `80:DE54` |
| `80:E0EF-E0F6` | 8 bytes | start row `ry` | `FF FE FC F8 F0 E0 C0 80`: rows `ry..7` | `80:E110` |
| `80:E0F7-E0FE` | 8 bytes | `80:DFFF + Y`, Y = `$F8..$FF` | `00 01 03 07 0F 1F 3F 7F`: rows `0..Y−$F9` | `80:E136` |
| `80:E17A-E181` | 8 bytes | start row `ry` | `01 03 07 0F 1F 37 73 FF`: rows `0..ry`, except `ry = 5`: `$37` = rows 0-2, 4, 5; `ry = 6`: `$73` = rows 0, 1, 4-6 | `80:E19D` |
| `80:E182-E189` | 8 bytes | `80:E08A + Y`, Y = `$F8..$FF` | `00 80 C0 E0 F0 F8 FC FE`: rows `$100−Y..7` | `80:E1C3` |
| `80:E320-E327` | 8 bytes | row 0-7 | `01 02 04 08 10 20 40 80` = `1 << row` | 10 × `LDA $E320,Y` (`80:DE8B`, `DED5`, `DF27`, `DF72`, `DFC6`, `E010`, `E062`, `E0AD`, `E20F`, `E236`) |
| `80:E328-E3A8` | 129 bytes | `rb` = `$01,$02,…,$80` | row of the bit: `00 01 02 03 04 05 06 07` at `80:E329`, `E32A`, `E32C`, `E330`, `E338`, `E348`, `E368`, `E3A8`; the other 121 bytes are `00` | `80:E25A` |

**Placement offsets** (`80:D156`/`80:D16E` primary, `80:D15E`/`80:D176`
alternate, signed words, index `$D4 = w·8 + walk`):

| `$D4` | walk | primary (dx, dy) | alternate (dx, dy) |
|-------|------|------------------|--------------------|
| 0 | 0 `CCDB` | (+1, 0) | (0, +1) |
| 2 | 2 `CD45` | (0, −1) | (+1, 0) |
| 4 | 4 `CDCF` | (0, +1) | (−1, 0) |
| 6 | 6 `CE36` | (−1, 0) | (0, −1) |
| 8 | 0 | (0, +1) | (+1, 0) |
| A | 2 | (+1, 0) | (0, −1) |
| C | 4 | (−1, 0) | (0, +1) |
| E | 6 | (0, −1) | (−1, 0) |

The four tables are overlapping windows of the 24 words at
`80:D156-80:D185` (`80:D156` = words 0-7, `80:D15E` = 4-11, `80:D16E` =
12-19, `80:D176` = 16-23), so the w = 1 primary is the w = 0 alternate.

**Slope chain ends** (`80:CE86` reads `80:CEFD` row and `80:CF05` case,
`80:CF0D` reads `80:CF84` row and `80:CF8C` case, by `e` = the expected
next shape):

| e | e & 7 | `80:CEFD` row | `80:CF05` case | `80:CF84` row | `80:CF8C` case |
|---|---|---|---|---|---|
| 16 | 0 | 0 | 2 | 3 | 1 |
| 17 | 1 | 4 | 0 | 7 | 1 |
| 18 | 2 | 7 | 1 | 4 | 0 |
| 19 | 3 | 3 | 1 | 0 | 2 |
| 20 | 4 | 7 | 2 | 4 | 1 |
| 21 | 5 | 3 | 0 | 0 | 1 |
| 22 | 6 | 0 | 1 | 3 | 0 |
| 23 | 7 | 4 | 1 | 7 | 2 |

**Lure offset `80:DC35`** (`80:DC35-DD34`, the listing's "gap 256
bytes"): 64 entries of 4 bytes, `+0` dx, `+2` dy (signed words), indexed
by `Y = angle & $FC`. The angle unit is 1/256 turn: 0 = +X, `$40` = +Y
(down). Read only at `80:D30A`, `80:D315` (node 0 + entry) and
`80:DB10`, `80:DB1A` (node 1 − entry); the entry is node 1 − node 0.

First quadrant, k = angle / 4:

| k | 0 | 1 | 2 | 3 | 4 | 5 | 6 | 7 | 8 | 9 | 10 | 11 | 12 | 13 | 14 | 15 | 16 |
|---|---|---|---|---|---|---|---|---|---|---|----|----|----|----|----|----|----|
| dx | 12 | 12 | 11 | 11 | 11 | 10 | 10 | 9 | 8 | 7 | 6 | 5 | 4 | 3 | 2 | 1 | 0 |
| dy | 0 | 1 | 2 | 3 | 4 | 5 | 6 | 7 | 8 | 9 | 10 | 10 | 11 | 11 | 11 | 12 | 12 |

The rest follows exactly from `entry[k+16] = (−dy[k], dx[k])`, a 90° turn
clockwise on screen, checked for all 64 entries. The octant mirror
`entry[16−k] = (dy[k], dx[k])` also holds. There is no generating code; a
port uses the 64 entries as data. Against `12·(cos, sin)(2πk/64)`:

- It **does not match rounding**: 40 of 64 entries differ (only
  k mod 16 ∈ {0, 1, 3, 8, 13, 15} match).
- It **does not match truncation**: 48 match, and the 16 entries with
  k mod 16 ∈ {1, 6, 10, 15} hold the larger magnitude (12 for 11.94, 10
  for 9.98).
- It equals `trunc(s·(cos, sin))` for any `s` in about `[12.0585,
  12.2350]` (scan in steps of 0.0005).

Entry lengths are 11.18-12.04 px, not exactly 12
(`tools/physcheck/lure_table_lengths.py`).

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

| dx | dy | `\|dy\| < \|dx\|` | `\|dy\| ≥ \|dx\|` |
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
| `80:C995-C99F`, `80:C9C9-C9D3` (unwrap) | `$4202/$4203` by one 16-bit `STA $4202` of `XBA(\|v\|) \| \|u\|` (`80:C998`, `80:C9CC`); the write to `$4203` starts the multiply | 8×8 unsigned: `$4202 = lo\|u\| \| hi\|v\|`, `$4203 = lo\|v\| \| hi\|u\|`, so `\|u\|·\|v\|` only when both are below `$100`; sign applied by hand | `$4216` word after `NOP; NOP; TYA; LSR` |
| `80:D1EC-D202`, `80:D21C-D232` (`80:D19E`), `80:DD92-DDA9`, `80:DDC5-DDDC` (`80:DD35`) | 16-bit `STA $4202` of `\|a\|` (also writes `$4203 = hi\|a\|`, starting a multiply), then 16-bit `STA $4203` of `\|b\|` (`$4203 = lo\|b\|` starts it again; also writes `$4204 = hi\|b\|`) | 8×8 unsigned `lo\|a\| · lo\|b\|`; sign applied by hand | `$4216` word after `NOP; NOP; TYA; LSR` |
| `80:B68F`, `80:B720`, `80:B8E4-B928` | divide and Mode 7 | line sprite spacing | |

The field runs in BG mode 1, so the Mode 7 multiplier is always usable.

## 6. Camera (`80:B25B`)

State: `$0218`/`$021A` camera X/Y (10.6; Y without bias), `$0232`/`$0234`
pan counters, `$0210`/`$0212` pixel scroll, `$0214`/`$0216` = camera `&
$FFC0`.

Horizontal (`80:B264-B31D`):

1. `p = $024C`; if `$0202` bit 9 (pause) the dpad Left/Right
   (`p >> 4 & $30`) also count as L/R.

`$0202` bit 9 is the pause flag. `80:EA95` (frame-loop step 4), outside a
demo, when `$0224 = $0C` (not during the exit-door sequence, which sets
`$0224 = 9` at `80:A848`; `80:B5ED` sets `$0C` at field setup) and Start
is newly pressed against `$0260` (`80:EAB0-EAC3`): `$0202 |= $0200`
(`80:EAD2`), sound `$18`, a text row through `80:EA7B`, sound command 4
with parameter 4 (`80:EAE1-EAED`); then a loop of `80:EB47` — one yield
with NMI uploads, the water `80:E65C`, the camera `80:B25B` and the sprite
builders, no player, actor or line update (`80:EB47-EB74`) — until Start
is released and pressed again or `$0202` bit 15 is set; Select (`$2000`)
there plays sound `$19` and opens the menu `82:AB17` during a replay
(`$0204` bit 8; a negative result sets `$0202` bit 15) or `82:AB25`
otherwise (`80:EB77-EBAE`). Leaving: sound `$18`, `80:EA8D`, `$0202 &=
~$0200` (`80:EB28`), sound command 4 parameter 5. So the dpad pans the
camera only while paused.
2. `$0232 = clamp($0232 − 1 + (L or R held ? 2 : 0), 0, $2F)`.
3. `z = $0801`; if `$0232 − 7 ≥ 8`: `z = (($0232 − 7) << 8) + 1` and
   `$0218 += 80:B253[(p & $30) >> 3]` (`0, +$80, −$80, 0` for none, R, L,
   both).
4. `c = $2000 − (z >> 1) − 1`; `d = $0404 − $0218 − c`; if `d ≥ 0`:
   `d −= z`, and `d < 0` means no move. Move `= clamp(d, −$140, $140)`
   (5 px per frame).
5. `$0218 = clamp($0218 + move, 0, $4000)`; `$0214 = $0218 & $FFC0`;
   `$0210 = $0218 >> 6` (via `ASL ASL ADC #0 XBA`).

Vertical (`80:B320-B3D3`): the same with `$0234` (cap `$27`), Up/Down only
while paused (`$0202` bit 9; index `(p & $0C00) >> 9`), centre `$5C00` against `$0406`, clamp
`0..$4800`, `$0212 = $021A >> 6`. When the scroll crosses an 8-px row,
`80:B3D8-B427` queues a two-row tilemap upload from `$7E:2000` (`80:8AA4`).
The pause paragraph above step 2 of the horizontal part says who sets bit 9.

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
`ref/phys/order.txt`, 38 screenshots every 30 demo frames. The first rows
of the table below (position, gravity, segment length, reel step, flight
speed, cast direction) were checked with a script that is no longer
available (see "Reproducibility" under Open); the others name their
script.

Lag frames: in 251 of the demo's 1108 video-frame steps `$0250` does not
advance — the game frame overran into the next video frame (the field
loop yields once per game frame at `80:8178`, docs/disasm.md "Kernel").
An end-of-frame snapshot on such a frame is taken in the middle of the
update, and the following video frame runs only the rest of it. Checks
that compare one snapshot with the next must skip them (CPU PC at the
snapshot outside the kernel's wait `80:80EA-80F7`; PC and `$0250` per frame
in `ref/re-physics/main/frames.txt`, from `mesen/line_pull_check.lua`). A
re-run of that script into `ref/re-physics3/main/` gives the same pull
results but other lag frames after frame 2349 (cause not examined).

| Claim | Result |
|-------|--------|
| Frame order `80:8795-87D2` | 4 of 4 sampled frames; `80:A37C` and `80:C84B` appear only while the line is out |
| Position += velocity (in the air, not on a ladder or ledge, not hooked) | 155 of 164 frames; 9 misses are landing, ceiling or cast frames |
| Gravity `+$12` | `+$0012` on 147 frames in the air; 144 frames with no change were not classified |
| `80:8C30` segment length | 99 of 99 |
| `$0602 = Σ` node lengths | 345 of 346 (the miss is the lag frame 2414, snapshot PC `80:CAB0`); `tools/physcheck/line_length_sum.py ref/phys` |
| `80:A37C` pull | 217 of 217 frames that run it (exact capture `ref/re-physics/main/pull.txt` by `mesen/line_pull_check.lua`, model `tools/physcheck/line_pull_model.py`; again 217 of 217 in `ref/re-physics3/main/`); the 4 misses of the end-of-frame check are lag frames |
| Reel step | Down+A: −2 ×36, −1 ×2, 0 ×46; Up+A: +2 ×24, +1 ×1, 0 ×15; A alone: 0 ×165 |
| Lure flight speed | 4 px per frame on 25 orthogonal frames |
| Cast direction | `$0608 = $A004` (left, facing left), `$A006` (Up), `$A007` (Up+Right) |
| `81:8B82` and the pixel queries (§4 "Collision verification") | 12520 of 12520 demo calls; 13911 of 13911 replayable calls on randomised maps and inputs |
| Field objects (§4 "Field objects", "Verification") | set-up dumps, lift timing, float-platform clamp, phase-plate/bridge `$0440` constants on 8 fields |
| Segment trace `80:DDE9`, cross product `80:DD35` (§5 "Census coverage and checks") | 20000 random segments and 5000 cross products: an interpreter of the ROM's own code and the pseudo-code agree on results, carry, widths and scratch cells |
| Lure orientation against `ref/phys/nodes.txt` (same) | `node1 − node0 = 80:DC35[$0508 & $FC]` 345 of 346 (the miss a lag snapshot); TURN3 rule 303 of 314 (3 lag snapshots, 8 blocked turns logged by `mesen/turn3_probe.lua`); TURN45 14 of 14 |

## Open

Closed since the previous list: the ladder, ledge-climb and death paths
(§3), `81:8B82` and the pixel queries (§4), the line solver
`80:C829-80:E31F` (§5), the writers of `$0614`, `$060E`, `$0410/$0412` and
`$20,X` (§3, §5 "Hooked actor and catch"), `$0202` bit 9 (pause, §6), the
field gimmick handlers (§4 "Field objects"), the frame-loop calls (§1
"Other per-frame calls"), the 4 pull misses and the length-sum miss (lag
frames, §5 and "Verification"), and why `tools/um_entries_phys.txt` changes
nothing (top of this document). Since then: node 0's flag bit 12 and
`$0608` bit 10 (no readers, §5 "Node flags", `$0608` table), what ends the
push-out, NODE1_OUT and escape loops (§5 "Top level"), the callers of
`81:8B82`/`81:8B6C` found by byte search (§4 "Callers of `81:8B82`"), the
second mover `81:9324` (§4), the owners of the `$0202` bit 1 setters (§4
"Hidden exit door"), what `82:924E` reads (§4 "Phase plates"), `82:8309`
with no line out (§4 "Float platforms"), `81:97CA` and `81:DD6D` (§1
"`81:DA2E`"), and the second knockback start `80:9241` (§3). In this pass:
the bridge pieces and their line pull (§4 "Plank bridges"), ids `$1C-$1F`,
`$23`, `$24` (§4 "Unused structures"), the indexed direct-page stores
against `82:924E`'s `$0000-$007F` (§4 "Phase plates"), the crawling
`$0A00` objects `81:E3BB`/`81:E3CB` (§1 "`81:DA2E`"), the `def+4` tests and
the sprite lists `$7E:8000` (§1), slot-0 spawn cells (§1 "`81:CBD0`"), the
`$0420` values at the fall-table read and `80:ACAE` (§3 "Deaths"), TURN45's
target after a cut or a failed SEARCH (§5 "Lure orientation"), frame 2596
and the 11 TURN3 frames (§5 "Census coverage and checks"), and the writers
of bank `$7F` (§4 "Pixel queries"). What remains, each with the reason:

**Never run on an emulator** (transcribed from the code only; the attract
demo does not reach them):

- Line pull steps 1 (actor hook, `80:A39C-A3C1`) and 3 (walking against the
  pull, `80:A3E9-A402`): no such frame in the demo.
- Line solver: the cut `80:CB82-CBC8`, the insert's shift loop
  `80:CBF3-CC18`, the aborts `80:C847`/`80:C8C8`/`80:C8F8`, most of the
  lure part (`80:D3BD-D41C`, `80:D42B-D49D`, `80:D4AB-D50D`,
  `80:D52B-D581`, `80:D587-D6E7`), the corner maintenance's moving-floor
  steps, push-outs and removals, SEARCH, NODE1_OUT's push, TURN45's
  ±`$20` turns, TURN3's blocked start and cut `80:DB75-DBDA`, the corner
  finder's re-walk, slope stubs and slope routines (full list in §5
  "Census coverage and checks"). The segment trace and `80:DD35` were
  checked instruction for instruction against an interpreter of the ROM
  code, so for those only the emulator run is missing.
- Ladder, ledge climb and deaths (§3): read from the code; the death paths
  `80:914E-9240` and `80:AA00-AE7F` did not run in the census.
- `81:8B82`: both slope bits set (`81:8F47`) and the floor-row clamp
  (`81:8DDA-8DE2`) never occurred in the logged calls; `81:8924` was never
  called.
- Read from the code only, no emulator check yet: `81:9324` with
  `81:950E` and `81:9636` (§4), `81:97CA` and `81:DD6D` (§1), `80:9241`
  (§3), the door conditions of `81:B849` and `81:C731` (§4).
- Also read from the code only (none ran in the 24000-frame census or a
  logged run): the bridge break and pieces `82:9725-9AF0` (no logged run
  broke a bridge), the crawling `$0A00` objects `81:E3BB-E63A`, the
  squashed sprite `80:ACAE-AE7F`, and ids `$1C-$1F`, `$23`, `$24` (no field
  uses them; `$23`/`$24` are summarised, not transcribed for a port).

**Not traced:**

- Solver: after TURN3's cut in a hooked frame in which every probe passed
  `80:D2FF`'s and `80:DDE9`'s early exits (node 0 within 12 px of x = 512
  with every tried end beyond it, or off the map's rows), TURN45's target
  comes from the `$86` an earlier routine of that frame left; that writer
  was not traced (§5 "Lure orientation", notes).
- Player paths: whether the ladder or ledge-climb tests can pass with the
  body below row 63 (border rows 64-67), which would bring their frames
  (`80:9384`, `80:93E3`, `80:9660`) to the fall-table read after `80:9170`,
  was not examined (§3 "Fall"). Actor type 0 (spawned by the death,
  `80:AAD7`) belongs to the actor system.
- Collision: indexed long stores into bank `$7E` were not all bounded
  against a carry into bank `$7F` (base + X ≥ `$10000`); the ones read
  have masked or small indexes (`80:8B75`-`80:8C21` `& $07FE`, the map and
  pool stores). Absolute and long stores and the data bank are settled (§4
  "Pixel queries").
- Frame loop: not every block move into bank `$7E` was followed to its
  destination (`80:AF04`, `82:D34A`, `82:D3EB`, `82:D3F7`); the sprite-list
  writers are the long stores named in §1.

**Reproducibility.** Every check a verified note cites now has its script
in the repository; each reads the ROM at run time through `tools/sfc.py`
(`tools/physcheck/romutil.py`) and holds no ROM bytes or tables. Mesen
scripts run with `python tools/mesen_run.py mesen/<name> --ref
<ref-folder>`:

| Check (section) | Script | Output |
|-----------------|--------|--------|
| line pull, lag frames (§5, "Verification") | `mesen/line_pull_check.lua`; `tools/physcheck/line_pull_model.py` | `ref/re-physics/main/` (re-run `ref/re-physics3/main/`) |
| `$0602` = Σ lengths ("Verification") | `tools/physcheck/line_length_sum.py ref/phys` | — |
| collision (§4 "Collision verification") | `mesen/collision_log_probe.lua`, `mesen/collision_fuzz_probe.lua`; `tools/physcheck/collision_model.py`, `collision_verify.py` | `ref/re-physics/collision/` (re-run `ref/re-physics3/collision/`) |
| callers of `81:8B82` (§4) | `tools/physcheck/reach.py` | — |
| field objects (§4 "Verification", "Fields") | `mesen/gimmick_probe.lua`; `tools/physcheck/field_objects_table.py` | `ref/re-physics/gimmicks/` (re-run `ref/re-physics3/gimmicks/`) |
| `82:924E` (§4 "Phase plates") | `tools/physcheck/phase_plate_runs.py`, `tools/physcheck/lowdp_stores.py LISTING`; `mesen/lowdp_write_probe.lua`, `mesen/phase_row0_probe.lua` | `ref/re-physics2/` (re-run `ref/re-physics3/`) |
| bank `$7F` writers (§4 "Pixel queries") | `tools/physcheck/bank7f_writers.py LISTING` | — |
| slot-0 spawn cells (§1) | `tools/physcheck/spawn_slots.py` | — |
| fall-table reads (§3) | `tools/physcheck/fall_table_reads.py` | — |
| full solid rows/columns (§5 "Top level") | `tools/physcheck/full_solid_lines.py` | — |
| slope chains (§5) | `tools/physcheck/slope_scan.py` | — |
| segment trace, `80:DD35` (§5) | `tools/physcheck/trace_check.py [N seed LISTING]` with `m65.py`, `trace_model.py`; `trace_closed_form.py`, `trace_edges.py`, `trace_e17a.py` | — |
| lure orientation, `80:DC35` (§5) | `tools/physcheck/lure_orientation_check.py ref/phys`, `lure_table_lengths.py`; `mesen/turn3_probe.lua` | `ref/re-physics3/turn3/` |

LISTING is a full `tools/dis65816.py` listing traced from every entry
file. Not in the repository: the script behind the first rows of the
"Verification" table (position += velocity, gravity, `80:8C30` segment
length, reel step, flight speed, cast direction); it is not among the
saved scratch scripts, so those rows rest on `ref/phys` and need a new
script to be re-checked.

## WRAM (for docs/wram.md)

| Address | Size | Meaning | Evidence |
|---------|------|---------|----------|
| `$0080-$0096`, `$00C0-$00CF` | | direct-page scratch shared by many routines (decompressor, floor movement, collision, ladder/ledge/death, line solver); each routine's use is named where it is transcribed. Collision: `$88`/`$8A` body x0 / top y being placed, `$8C`/`$8E` the same at entry, `$83` largest floor kind, `$85-$87` floor cells' `shape·8 + row`, `$94` map index, `$C0`/`$C2` column masks, `$CC` row-in-cell source, `$CE` target y | `81:8B8F`, `81:8BB0`, `81:8BBB`, `81:8BC0`, `81:8BC6`, `81:8BF1`, `81:8C3D`, `81:8CDD`, `81:8E2D-8E6F`, `81:8F17` |
| `$00CA` | 2 | `81:8B82` result (§4 "Move with collision", result table) | `81:8B87-9066` |
| `$0000-$007F` | | no store with D = 0 in field play (direct operands: only `STA $08`, `81:BAA4`; none of the 1014 indexed direct-page stores can address it, §4 "Phase plates"; a write watch saw none); `82:924E` reads the word at `$0000 + o` (0) as a cell index | `82:924E`, `81:BAA4`, `80:8040-806D` |
| `$7E:8000-$7E:AFFF` | | actor and object sprite lists: word `[2c]` = offset of entry c's frame list (8 bytes a frame), then the frame lists and pieces; built at field set-up | `81:ED87`, `81:EE41`, `81:F0A0-F1FE`, `81:E7F3-E809` |
| `$0080-$008E` | | `81:97CA`: `$80`/`$82` floor/ceiling candidate y, `$84` biased \|vx\|, `$88`/`$8A` biased distances, `$8C` result (wall bits), `$8E` old y | `81:97CF-98D0` |
| `$0080-$008A` | | `81:950E`: `$80-$82` cell pointer, `$83` row start, `$84` pixel column, `$85` end of the shape's column entries, `$86`/`$87` first/last row masks, `$88` rows left, `$89` cell rows, `$8A` pixel row; `81:9324` uses `$80`/`$81` as the push distances | `81:9535-9617`, `81:937F-93A7` |
| `$00C8-$00DE` | | `81:9324`: `$C8` x, `$CA` y being placed, `$CC`/`$CE` box left/top (also `81:950E`'s input), `$D0` box top for the row, `$DA`/`$DC` target y and its box top, `$DE` result (15 pushed up, 14 pushed down, 13/12 wall moving left/right, 0 stopped) | `81:9329-9343`, `81:9353-935F`, `81:9513`, `81:945D-94B8` |
| `$00E0-$00E3` | 1 each | `81:950E`: solid rows of each cell row of the 12 × 12 box, then a 0 | `81:9600`, `81:9617-9619`, `81:94F0` |
| `$0086` | 2 | line solver input: bit 15 runs the lure part in the `$8000` state and SEARCH; otherwise TURN45's target angle (`$FFFF` from the re-hook, node 2 → node 1 while retracting, lure angle·4 `^ $200` after LOST/OFFMAP); the segment trace overwrites it with \|dy\| | `80:D3AE`, `80:DA15`, `80:DAD2`, `80:C06F`, `80:C1DF`, `80:D50B`, `80:D59E`, `80:DE1D` |
| `$0088`/`$008A`, `$008C`/`$008E` | 2 each | segment trace `80:DDE9` input: start pixel, end pixel (TURN3 copies the end to node 1) | `80:C89A-C8A6`, `80:D307-D318`, `80:DC21-DC28` |
| `$00C0`/`$00C2` | 2 each | segment trace output: first solid pixel (carry set); input of the corner finder, `80:D19E`, `80:DD35` | `80:E25F-E280`, `80:E144-E176`, `80:E1D1-E204` |
| `$00D0-$00DE` | | corner finder: `$D0` direction sector, `$D2` walk index, `$D4` placement index, `$D8`/`$DA` corner pixel (pivot), `$DC`/`$DE` new node position (also the cut point) | `80:CC5F`, `80:CC71`, `80:CFC4`, `80:CF94`, `80:CFB5`, `80:CFCC`, `80:CFD4`, `80:CB86-CB8C` |
| `$00F8-$00FF` | 8 | segment trace: the 8 column masks of the current cell (overwrites the player's pad copies; the line update runs after the player update) | `80:E2B5-E2DC` |
| `$0202` | 2 | bit 9 = paused (dpad pans the camera); bit 1 = shows the hidden exit door, set by actor type `$30` (`81:B849`, fields `$08`, `$3B`) and types `$39`/`$3B` (`81:C731`, fields `$3D`, `$3C`) | `80:EAD2`, `80:EB28`, `80:B264`; bit 1: `82:A38D` (reader), `81:B8D2-B8D5`, `81:C76C-C76F` |
| `$0210`/`$0212` | 2 | BG1 scroll = camera `>> 6` | `80:B31D`, `80:B3D3` |
| `$0214`/`$0216` | 2 | camera X/Y `& $FFC0` | `80:B314`, `80:B3CA` |
| `$0218`/`$021A` | 2 | camera X/Y, 10.6 | `80:B30E`, `80:B3C4` |
| `$021E` | 2 | line dot sprites used | `80:B611`, `80:BCB7` |
| `$0224` | 2 | line-dot sprite cap: `$0C` at field setup, 9 from the exit door on; pausing needs `$0C` | `80:B5F2`, `80:A848`, `80:B74C`, `80:EAB0` |
| `$0226` | 2 | also cleared by the crushed death so the squashed tiles are uploaded again | `80:AC67`, `80:A619-A624` |
| `$0232`/`$0234` | 2 | camera pan counters | `80:B29A`, `80:B34F` |
| `$023C` | 2 | second random state (algorithm of `81:D361`), seeded with the field number; spawn waves, spawn-cell inits, `$0A00` objects | `81:D278`, `81:D346-D360` |
| `$0250` | 2 | frame counter in the field loop | `80:8792`, `80:9868` |
| `$0252` | 2 | also `−1` per second of play while non-zero | `80:E9A8-E9AD` |
| `$025C` | 1 | bits 0-3: perch spot n on the player taken by a `81:DD6D` creature (`81:E2C7[4n]` = `1 << n`); cleared by each `81:D179` init, set when one settles, cleared when it leaves | `81:D1BA`, `81:DE46`, `81:E02E`, `81:E294` |
| `$026B` | 2 | occupied actor slots | `81:9A8C`, `81:CC83`, `81:CCAD`, `81:CF62`, `81:9C18`, `81:C753` |
| `$0318-$031F` | 4×2 | HUD time cells: minutes, colon, tens, units (tile `$90 + digit`, colon `$9B`; attribute `$30`, `$34` at ≤ 0:30) | `80:E9FF-EA5D`, `80:836F-837B` |
| `$0254-$0256` | 3 | high score, BCD (updated when the score passes it) | `80:E84A-E864` |
| `$0257-$0259` | 3 | score, BCD, capped at 999999; nothing added during a demo | `80:E820-E846` |
| `$025A` | 1 | the BCD play count (−1 per pass that does not exit, `80:85AB`; docs/disasm.md "Top level"); a caught actor with `def[$10] < 0` adds 1 (cap `$99`) | `80:E8F8-E904` |
| `$0260` | 2 | Start/Select edge state for the pause (`$1000`/`$2000`) | `80:EABE`, `80:EB43`, `80:EBC2` |
| `$027C`/`$027E` | 2 | OAM builder bounds | `80:9036` |
| `$0400` | 2 | player flags | `80:90B9`, `80:9E2D` |
| `$0402` | 2 | player foot offset: written by `81:8B82` on every call (0 flat, `$40` no floor, `min(e, 3) << 6` or `$80` on a one-sided slope) | `81:8BC8`, `81:8FB3-8FC7`, `81:8FDE-8FE1` |
| `$0410`/`$0412` | 2 | player half-width / half-height for actor contact, 6 / 10 | `80:90D4`, `80:90DA`, `81:9B59`, `81:9B79` |
| `$0404`/`$0406` | 2 | player X (10.6) / Y (10.6 + `$4000`) | `80:9E35`, `80:9E39` |
| `$0408`/`$040A` | 2 | player velocity, 10.6 | `80:9E3D`, `80:9E41` |
| `$040C`/`$040E` | 2 | player pixel X / Y | `80:9E4C`, `80:9E5C` |
| `$0420` | 2 | player animation frame (also the knockback frames, `STA $20,X`) | `80:98E3`, `80:9DE7`, `80:9DFE` |
| `$0424` | 2 | walk animation phase | `80:9B31` |
| `$0426` | 2 | crouch / landing counter | `80:98D8` |
| `$0428` | 2 | air speed limit | `80:9ADD` |
| `$042A` | 2 | crouch line-pull accumulator | `80:9C4A` |
| `$042C`/`$042E` | 2 | line pull this frame | `80:A43E` |
| `$0434` | 2 | knockback timer/kind (`$78` or `$178` from `80:91D4`) | `80:9767`, `80:9225` |
| `$0436` | 2 | ledge-climb progress `0..$27`, then an 8-frame cooldown; no ladder code touches it | `80:9613`, `80:969E`, `80:97BE-97C3`, `80:9CD0`, `80:9DB6` |
| `$0438` | 2 | invulnerability timer (`$3C` from `80:91D4`; set to 2 by a hit while it, `$043A` or `$043C` runs) | `80:978F`, `80:91E5`, `80:923C` |
| `$043A` | 2 | exit-door sequence; `$043B` exit index | `80:A82B` |
| `$043C` | 2 | death sequence: low byte frames left, high byte path (0 fall, 1 crushed, `$FF` hop) | `80:91CD`, `80:AA00-AA25` |
| `$043E` | 1 | death sub-state (fall frame counter, crushed free rows, hop phase bits 0-1); no exit-door code touches it; the crushed path stores it as a word, clearing `$043F` | `80:AAFD`, `80:ABF6`, `80:AC4C`, `80:AC53`, `80:AA3B-AA6E` |
| `$043F` | 1 | walk-release timer | `80:99F6` |
| `$04A0-$04A7` | 4×2 | spawn group i cooldown, frames | `81:CB98`, `81:CC09-CC11`, `81:CC54` |
| `$04A8-$04AF` | 4×2 | load of one live actor of group i (record `$0C+2i`) | `81:CBA3`, `81:CC57`, `81:CCA3`, `81:9C33` |
| `$04B0-$04B7` | 4×2 | group i limit: spawns while wave + `$04C0` < limit (record `$0D+2i`) | `81:CBAD`, `81:CC1F` |
| `$04B8-$04BF` | 4×2 | spawn wave phases, `+= $44/$36/$54/$90` per frame | `81:D27F-D294`, `81:D298-D2C2`, `81:D2C7` |
| `$04C0` | 2 | total load of live grouped actors | `81:9A8F`, `80:B137`, `81:CC5E`, `81:CCAA`, `81:9C3B` |
| `$04DC` | 2 | spawner frame counter | `81:CB7D`, `81:CBD4` |
| `$04DE` | 2 | sum of `$04E0-$04FF` ≈ player's mean Y (10.6 + `$4000`) over 64 frames | `81:CB7A`, `81:CBFA`, `81:CD56` |
| `$04E0-$04FF` | 16×2 | ring of `$0406 >> 4`, one sample per 4 frames | `81:CB84`, `81:CBF4` |
| `$0440-$044F` | 2×8 | kind vertical speed, px | `82:8041`, `80:D3CC` |
| `$0450-$045F` | 2×8 | kind conveyor speed, 10.6 | `82:803E`, `80:990F` |
| `$0460-$046F` | 2×8 | kind conveyor whole-pixel step | `82:812D` |
| `$0470-$0477` | 1×8 | kind flags | `82:804E`, `80:C08B` |
| `$0478-$047F` | 1×8 | kind conveyor fraction | `82:811D` |
| `$04C2-$04C9` | 2×4 | door cells | `80:A818` |
| `$0500-$05FF` | 16×16 | line nodes 0..n+1 (n ≤ 14, so the player node reaches node 15 at `$05F0`); the line reset clears only `$0500-$05EF`; removing the last corner reads node n+2 (`$0600-$0609` when n = 14) | `80:C83A-C846`, `80:CBC9-CBD5`, `80:C86A-C874`, `80:D9D1-D9E3`, `80:D87F-D891` |
| `$0600` | 2 | last corner node offset `$10·n`, `$10..$E0` (the insert refuses at `$E0`; at most 13 corners, nodes 2..n) | `80:BF88`, `80:CA4D`, `80:CBC9-CBD5` |
| `$0602` | 2 | line length, px | `80:CAD5` |
| `$0604` | 2 | rest length, biased `$8000` | `80:C5EC` |
| `$0606` | 1 | reel repeat state | `80:C581` |
| `$0608` | 2 | line flags (§5); bit 10 cleared at the start of every solve and set by the moving-floor and conveyor paths, read nowhere; bit 9 set by both cuts, which also clear bits 13-14 | `80:BF36`, `80:D396`, `80:D3C2`, `80:D6CC`, `80:CBB0-CBB9`, `80:DBC9-DBD2` |
| `$060A` | 2 | diagonal flight fraction | `80:C297` |
| `$060C` | 2 | hooked actor | `80:C30E` |
| `$060E` | 2 | actor pull scale: 0 at the cast, `$0800` while a hooked actor runs | `80:A39C`, `80:BF91`, `81:9D9F` |
| `$0610`/`$0612` | 2 | lure offset on actor | `80:C45B` |
| `$0614` | 2 | caught-actor timer (`$0200`, down by `def[$0E]`-based steps) | `81:9BDA`, `81:9CC7`, `81:9D1C`, `80:BE7D`, `80:C452` |
| `$0616` | 2 | rod angle | `80:A5BD` |
| `$0618`/`$061A` | 2 | rod tip position | `80:A672`, `80:A631` |
| `$061C` | 2 | cast timer | `80:BF9A` |
| `$061E` | 2 | rest-length change run | `80:C5EF` |
| `$0620` | 2 | over-stretch accumulator | `80:C62E` |
| `$0622-$062C` | 2 each | free lure (pos 12.4, vel, angle, spin) | `80:C73B-C760` |
| `$062E` | 2 | solver iteration budget: `$40` per solve, −1 per corner-finder re-walk and per corner push-out step; 0 aborts the line update (`80:C847` → `80:BE93`) | `80:C852-C855`, `80:D087-D08F`, `80:D804-D809`, `80:D956-D95B` |
| `$0630` | 2 | pad at cast | `80:BEBC` |
| `$0660-$066F` | 2×8 | field gimmick ids (field record bytes `$14-$1A`) | `81:ED1D` |
| `$0670-$067F` | 2×8 | gimmick structure pointers (`82:A75B`, 64 ids) | `81:ED4E` |
| `$0680-$06FB` | pool | object data: saved BG1 words of ids `$10/$11` (`$24` per slot), bridge blocks | `82:837D`, `82:90A2`, `82:931C` |
| `$06FC` | 2 | bytes used in `$0680` (max `$7C`) | `82:8065`, `82:8380-838B` |
| `$06FE` | 2 | bytes used in `$7E:5800` (max `$0800`) | `82:8068`, `82:8398-83A3` |
| `$0700-$07DF` | 7×`$20` | object workspace, slot t at `$0700 + $20(t−1)` | `82:8058-8063`, `82:806D-808D`, `82:815D-8175` |
| `$0A00-$0B7F` | 12×`$20` | second object list (layout §1 "Other per-frame calls") | `81:D998`, `81:DA2E`, `81:DA04-DA2C` |
| `$0BB0` | 2 | wave-row offset: `+$10` per wave-tile cycle, `+1` per frame on moving water | `80:E753-E75A`, `80:E638`, `80:E691` |
| `$0BB8` | 2 | water current: 1 every frame on moving water, else 0 | `81:ECD9`, `80:E632-E635`, `80:993B` |
| `$0BBA` | 2 | change of the water height this frame, px | `80:E62C-E62F`, `81:DB8B` |
| `$0BBC`/`$0BBE` | 2 | water surface Y (10.6 + `$4000`); `$0BBE` is one update older | `81:ECCD`, `81:D3AC`, `80:E5EA-E5ED` |
| `$0BC2` | 2 | wave-tile accumulator (high byte = tile frame), `$FFFF` at set-up | `80:E70B`, `80:E732-E750` |
| `$0BC4` | 2 | its rate per frame (`$14` / `$20`); 0 in the ending | `80:E72C`, `80:86BA` |
| `$0BC6` | 2 | its wrap (`$0400` / `$0600`) | `80:E721` |
| `$0BC8` | 2 | splash cooldown | `81:D3E5` |
| `$7E:4000-40FF` | | map rows −4..−1 (edge copies); `81:8800` reads them with Y + `$20`; the segment trace reads only row −1 (`$7E:40C0`) for every negative row | `80:B15B`, `81:8835`, `80:E293-E29C`, `80:E2F5-E2FE` |
| `$7E:5100-51FF` | | map rows 64..67 (edge copies); the segment trace reads row 64 (`$7E:5100`) for rows 64..575 | `80:B15B`, `80:E284-E291`, `80:E2E6-E2F3` |
| `$7E:5800+` | pool | ids `$10/$11`, per run: `+0` first cell, `+2` ±`$12`, `+4` phase, `+6` tile words per pair | `82:90D2-90E9`, `82:917C-9209` |
| `$7E:6000-617F` | 384 | squashed player tiles (crushed death), written with DB = `$7E`: 3 × 4 tiles, the frame at `$8F:8000 + $4680` sampled into the bottom `a` rows (§3 "Crushed") | `80:ACB7-ACBC`, `80:ACAE-AE7F` |
| `$7E:4100-50FF` | 64/row | field map cells (shape << 3 \| kind); also written in play by the objects (§4) and by the `81:DD6D` creatures (marker bytes 4-6 or 0, shape 0) | `80:AFB0`, `81:88C6`, `81:E109-E12F` |
