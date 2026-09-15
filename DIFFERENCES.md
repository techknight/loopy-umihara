# Differences from the SNES original

Every deliberate way this port differs from Umihara Kawase on the Super
Famicom. Anything not listed here is meant to behave exactly as the original,
and a difference that is not listed is a bug.

Each entry names what the original does (with the routine or data it comes
from, as `BB:AAAA`), what the port does instead, and why.

| # | Area | Original | Port | Reason | ROM reference |
|---|------|----------|------|--------|---------------|
| 1 | Controls | SNES pad: B jump, A cast (Y = A, X = B), L/R pan, Start; Select unused | Loopy A = SNES B, B = A, C = Y, D = X, L/R, Start (default, owner to confirm) | different pad | kernel read `80:80FB`, uses `docs/physics.md` "Pad bits" |

Candidates still to be decided with the project owner (not yet
differences): water brightness, sprite overflow, field `$06` palette,
game-over spotlight (`docs/video-design.md` sections 10-11); instrument
mapping, dynamics, pan/echo, pitch motion, effects over music
(`docs/audio-port.md`).
