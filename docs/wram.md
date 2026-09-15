# WRAM map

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
| `$0240` | 2 | pad 1 | `80:80FB` |
| `$0242` | 2 | pad 2 | `80:810F` |
| `$024A` | 2 | set `$FFFF` at boot, open | `80:80E2` |
| `$024C` | 2 | copy of pad 1 | `80:8137` |
| `$024E` | 2 | copy of pad 2 | `80:813D` |
| `$0280-$02F1` | 7/entry | VRAM transfer queue (size, VRAM addr, 24-bit src; size 0 ends) | `80:83EC` |
| `$02F2` | 2 | VRAM queue write pointer | `80:842D` |
| `$0BC0` | 1 | value the IRQ writes to `$2100` | `80:8457` |
| `$1840-$19FF` | | sound driver work area (cleared by the upload) | `9D:801A` |
| `$1900` | 2 | sound command (0 = none) | `9D:80F1` |
| `$1902` | 2 | sound command parameter | `80:8158` |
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
