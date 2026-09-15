# WRAM map

Subsystem maps live beside their subsystem and are not repeated here:
the player, line, camera, map cells and kind tables in
[physics.md](physics.md#wram-for-docswrammd); decompressor scratch, tile
upload, HDMA tables and palettes in [gfx.md](gfx.md#wram); field record
copies, actors/objects, water and the time limit in
[fields.md](fields.md#wram); the sound driver's work area and requests in
[audio.md](audio.md#wram-for-docswrammd). This file keeps the kernel,
NMI, input, title/demo and cross-cutting cells.

Bank `$7E` unless noted (the game runs with DB=$80 and D=$0000, so `$0000-
$1FFF` is the low-RAM mirror). Each row cites the code that reads or writes
it; meanings stay "open" until a writer and a reader both agree.

| Address | Size | Meaning | Evidence |
|---------|------|---------|----------|
| `$0200` | 1 | frame counter, `INC` every NMI | `80:81BE`; kernel waits on it `80:80EA` |
| `$0201` | 1 | NMI upload control: bit 7 = do uploads, bit 6 = re-arm only, bit 4 = extra `$0300` transfers | `80:81C1`, `80:819D`, `80:8343` |
| `$0208` | 8 | warm-boot signature (copy of `80:845C`) | `80:8029`, `80:8074` |
| `$0210` | 2 | BG1 H scroll → `$210D` | `80:83AE` |
| `$0212` | 2 | BG1 V scroll + 1 → `$210E` | `80:83BA` |
| `$021C` | 1 | HDMA enable shadow → `$420C` | `80:83D2` |
| `$0220` | 2 | OAM DMA size and extra-transfer bound | `80:81DC`, `80:82E0` |
| `$0222` | 2 | follow-on value for `$0220` | `80:832D` |
| `$0226-$022C` | 2 each | VRAM block upload requests (bit 15 = done) | `80:81EC-82DD` |
| `$0236` | 2 | OAM address → `$2102` | `80:83C7` |
| `$0238` | 2 | CGRAM upload: first colour (bit 15 = done) | `80:8380` |
| `$023A` | 2 | CGRAM upload: colour count | `80:839C` |
| `$0202` | 2 | state flags: bit 15 stops the title timeout, bit 14 = exit taken (open) | `80:EC3D`, `80:858C` |
| `$0204` | 2 | flags: `$8000` at play start, bit 10 set on the short-time path, bit 0 cleared per pass (open) | `80:852D`, `80:854B`, `80:8557` |
| `$023E` | 2 | random number state | `81:D363`, `81:D378` |
| `$0240` | 2 | pad 1 (Y merged into A, X into B); replaced by the demo in playback | `80:80FB`, `80:8B1F` |
| `$0242` | 2 | pad 2 | `80:810F` |
| `$0244` | 2 | pad 1 new presses | `80:8BC8` |
| `$0246` | 2 | pad 2 new presses | `80:8BDA` |
| `$0248` | 2 | NOT pad 1, previous frame | `80:8BD1` |
| `$024A` | 2 | NOT pad 2, previous frame (`$FFFF` at boot) | `80:80E2`, `80:8BE3` |
| `$024C` | 2 | copy of pad 1 | `80:8137` |
| `$0250` | 2 | title frame count | `80:EC2E` |
| `$0252` | 2 | `$0708` or `$012C` at play start, `-$14` per pass, floor 0 (open) | `80:853C`, `80:859A` |
| `$025A` | 1 | BCD count, `-1` per pass; borrow ends play (open) | `80:85AB` |
| `$0262` | 2 | demo input pointer (16-bit part) | `82:AAE6`, `80:8B49` |
| `$0264` | 1 | demo input bank | `82:AAE0` |
| `$0265` | 1 | demo input count (set 1 at start) | `82:AAEC`, `80:8AF5` |
| `$025B` | 1 | current field number | `80:8511`, `80:9086` |
| `$0270` | 2 | title result (`$FFFF` on timeout) | `80:EC4A` |
| `$0272` | 2 | title timeout, 1500 frames | `80:EC07`, `80:EC42` |
| `$0274` | 2 | title: result gets bit 15 when 100 (open) | `80:EC54` |
| `$043B` | 1 | low 2 bits pick the exit (field bytes `$21-$24`) | `80:85CB` |
| `$024E` | 2 | copy of pad 2 | `80:813D` |
| `$0280-$02F1` | 7/entry | VRAM transfer queue (size, VRAM addr, 24-bit src; size 0 ends) | `80:83EC` |
| `$02F2` | 2 | VRAM queue write pointer | `80:842D` |
| `$0BC0` | 1 | value the IRQ writes to `$2100` | `80:8457` |
| `$1840-$19FF` | | sound driver work area (cleared by the upload) | `9D:801A` |
| `$1900` | 2 | sound command (0 = none) | `9D:80F1` |
| `$1902` | 2 | sound command parameter | `80:8158` |
| `$1A00` | 2 | current song (low 6 bits), bit 15 = set, bit 14 picks command-4 parameter 10 | `80:890D`, `80:EDBF` |
| `$1A06` | 2 | sound request: bit 15 = pending, low byte indexes `80:89C9` | `80:8142` |
| `$1BE0` | 544 | OAM shadow | `80:81D3` |
| `$1E38-$1F37` | 64×4 | task stacks | `80:808D` |
| `$1F00-$1F07` | 2×4 | task saved S | `80:80A1`, `80:8187` |
| `$1F10` | 2 | pointer to current task's S slot | `80:816B`, `80:8183` |
| `$1F12` | 2 | kernel S while a task runs | `80:816E`, `80:8189` |
| `$5200+` | 2/colour | CGRAM shadow (DMA source) | `80:838B` |
| `$7E:AFFC-B003` | | set by `82:C3BD` at boot | `82:C3C2` |

Direct page scratch used by the decompressor (`80:8F34`): `$80-$82` source,
`$83-$85` callback, `$86` countdown, `$88/$89` flags, `$90` out position,
`$92` history index, `$C0-$CF` history.
