#!/bin/bash
# Umihara Kawase for the Casio Loopy
# Copyright (C) 2026 Derek Quenneville
# SPDX-License-Identifier: GPL-2.0-or-later
#
# The verification ladder: everything that must be green before a change to
# the translated core or the renderer is committed. Regenerates from the
# committed generator, builds the host binaries, compares the picture
# against the reference renderer (src/snes/ppu_render.c), compares the boot
# trace against Mesen's, and runs scripts/check.sh.
#
# It changes nothing and needs no emulator, so it does not take the shared
# LoopyMSE lock. For speed measurements see docs/port-design.md, which gives
# the commands and the content-matched method they must follow.
#
# Usage: scripts/verify.sh
#   UM_REF=DIR     where Mesen's reference traces live (default ../ref)
#   UM_MOVIE=FILE  also a long input schedule in test/input format (TASVideos
#                  movie 2823M's, made by tools/tas_bizlog.py; nothing from
#                  the movie is in the repo): every frame of it must be exact
#                  too, and no host check may fire. UM_MOVIE_FRAMES: how
#                  many frames (default 45000, the movie's). Some minutes.
#
set -e
SRC="$(cd "$(dirname "$0")/.." && pwd)"
cd "$SRC"
REF="${UM_REF:-$SRC/../ref}"
MAKE="$(command -v gmake || command -v make)"
ROM="$(python3 tools/sfc.py --path)"
fail=0

echo "== regenerate from the committed generator"
"$MAKE" -s -f Makefile.host gen 2>&1 | tail -2

echo "== host builds"
"$MAKE" -f Makefile.host > /tmp/um-verify-host.log 2>&1 ||
	{ echo "host build FAILED"; grep -E " error|undefined" /tmp/um-verify-host.log | head -5; exit 1; }
"$MAKE" -f Makefile.host BIN=umhost-vid OBJDIR=obj-vid > /tmp/um-verify-vid.log 2>&1 ||
	{ echo "video build FAILED"; grep -E " error|undefined" /tmp/um-verify-vid.log | head -5; exit 1; }

# The renderer runs with the original's wave-row strobe here, so the picture
# is still proved exact; the cartridge draws it every frame (DIFFERENCES.md).
echo "== picture vs the reference renderer"
for run in "3300:" "3000:test/input/field0_demo0.txt"; do
	frames="${run%%:*}"; input="${run#*:}"
	# `env`, not a bare prefix: a VAR=value word that comes out of an
	# expansion is taken as the command name, not as an assignment.
	out="$(env UM_WAVE_STEADY=0 ${input:+UM_INPUT=$input} ./umhost-vid vidcmp "$ROM" "$frames" 2>&1 |
	       grep -E "^all:" | head -1)"
	echo "  ${input:-no input}: $out"
	case "$out" in
	*"$frames frames, $frames exact"*) ;;
	*) echo "  PICTURE NOT EXACT"; fail=1 ;;
	esac
done
if [ -n "$UM_MOVIE" ]; then
	frames="${UM_MOVIE_FRAMES:-45000}"
	# A host check that fires (decimal mode, data bank: xlat.h) stops the
	# run, so the "all:" line goes missing and the step fails.
	out="$(env UM_WAVE_STEADY=0 UM_INPUT="$UM_MOVIE" ./umhost-vid vidcmp "$ROM" "$frames" 2>&1 |
	       grep -E "^all:" | head -1)"
	echo "  movie ($UM_MOVIE): ${out:-stopped early (a host check fired?)}"
	case "$out" in
	*"$frames frames, $frames exact"*) ;;
	*) echo "  MOVIE PICTURE NOT EXACT"; fail=1 ;;
	esac
	# The cartridge draws BG3's wave row every frame (decision V1), so its
	# picture differs from the reference on play's odd frames by that band.
	# From the ending on there is no water, and it must be exact: a stale
	# setting once lit BG3 there and showed garbage over the credits.
	if [ "$frames" -ge 45000 ]; then
		bad="$(env UM_WAVE_STEADY=1 UM_INPUT="$UM_MOVIE" ./umhost-vid vidcmp "$ROM" "$frames" 2>&1 |
		       awk '/^ +[0-9]+-[0-9]+:/ { split($1, r, "-"); if (r[1] + 0 >= 36400 && $2 != $4) n++ } END { print n + 0 }')"
		echo "  movie, steady wave row: ranges from frame 36400 not exact: $bad"
		[ "$bad" = 0 ] || { echo "  STEADY-WAVE ENDING NOT EXACT"; fail=1; }
	fi
fi

# The HUD's place stepped by Start+R (DIFFERENCES.md row 12): standing in
# field 0 with the cartridge's steady wave row, a run that steps at frame
# 3000 must show the same pictures from that frame on as a run in the new
# place throughout. A stale union once lit the old place's lines, and
# BG3's hidden rows, on alternate frames after a step.
echo "== HUD steps against runs in the new place throughout"
hd="$(mktemp -d)"
hlist="$(seq -s, 3000 1 3030)"
hud_run() {   # folder, env...
	local d="$1"; shift
	mkdir -p "$d"
	env UM_WAVE_STEADY=1 UM_INPUT=test/input/field0_idle.txt "$@" \
		./umhost-vid vidcmp "$ROM" 3031 100000 "$d" "$hlist" > /dev/null 2>&1
}
hud_run "$hd/s01" UM_HUD_AT=3000=1
hud_run "$hd/c1" UM_HUD=1
hud_run "$hd/s12" UM_HUD=1 UM_HUD_AT=3000=2
hud_run "$hd/c2" UM_HUD=2
hud_run "$hd/s20" UM_HUD=2 UM_HUD_AT=3000=0
hud_run "$hd/c0" UM_HUD=0
hbad=0
hn=0
for p in s01:c1 s12:c2 s20:c0; do
	for f in "$hd/${p%%:*}"/f*.ppm; do
		hn=$((hn + 1))
		cmp -s "$f" "$hd/${p#*:}/$(basename "$f")" || hbad=$((hbad + 1))
	done
done
echo "  frames compared $hn, differing $hbad"
[ "$hn" -gt 0 ] && [ "$hbad" = 0 ] || { echo "  HUD STEP NOT CLEAN"; fail=1; }
rm -rf "$hd"

echo "== boot trace vs Mesen"
if [ -f "$REF/wram_apu_3200.txt" ]; then
	T="$(mktemp)"
	./umhost boot "$ROM" 3200 "$T" > /dev/null
	# $0200 (the original's extra lag NMIs) and the frame-1 CGRAM/OAM sample
	# (Mesen's power-on contents against our zeroed arrays) always differ.
	out="$(python3 tools/tracecmp.py "$REF/wram_apu_3200.txt" "$T")"
	echo "$out" | sed -n '2,12p'
	for key in "low(0000-1FFF)" "high(2000-1FFFF,every30)" "vram(every30)"; do
		echo "$out" | grep -q "$key: all equal" || { echo "  $key DIFFERS"; fail=1; }
	done
	rm -f "$T"
else
	echo "  skipped: no $REF/wram_apu_3200.txt (mesen/wram_trace.lua writes it)"
fi

echo "== goldens"
scripts/check.sh > /tmp/um-verify-check.log 2>&1 || fail=1
grep -c "input trace golden ok" /tmp/um-verify-check.log | sed 's/^/  input goldens ok: /'
grep -E "all green|FAILED" /tmp/um-verify-check.log | tail -2 | sed 's/^/  /'
grep -q "all green" /tmp/um-verify-check.log || fail=1

if [ "$fail" = 0 ]; then
	echo "== verify.sh: all green"
else
	echo "== verify.sh: FAILED"
	exit 1
fi
