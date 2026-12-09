#!/bin/bash
# Umihara Kawase for the Casio Loopy
# Copyright (C) 2026 Derek Quenneville
# SPDX-License-Identifier: GPL-2.0-or-later
#
# Everything that must be green before a commit: the host build's selftests
# under the sanitisers, the ROM identification, the committed goldens, and
# the guard against ROM-derived bytes in the tree. Extended as the phases add
# checks (decompressor selftests, demo replays, audio bake).
#
# Usage: scripts/check.sh
#
set -e
SRC="$(cd "$(dirname "$0")/.." && pwd)"
cd "$SRC"

echo "== host selftest"
MAKE="$(command -v gmake || command -v make)"
"$MAKE" -s -f Makefile.host check

echo "== ROM identification"
python3 tools/sfc.py

echo "== decoders against the ROM"
(cd tools && python3 um_demo.py --hash) | diff - test/golden/demo_sha1.txt && echo "demo golden ok"

echo "== translated core with input (schedules checked against the original in docs/port-design.md)"
ROM="$(python3 tools/sfc.py --path 2>/dev/null || true)"
if [ -x ./umhost ] && [ -n "$ROM" ]; then
	T="$(mktemp)"
	# Golden lines: "<sha1>  <schedule name>.<frames>" for test/input/<name>.txt
	while read -r sum id; do
		name="${id%.*}"; frames="${id##*.}"
		UM_INPUT="test/input/$name.txt" ./umhost boot "$ROM" "$frames" "$T" >/dev/null
		if [ "$(sha1sum "$T" | cut -d' ' -f1)" = "$sum" ]; then
			echo "input trace golden ok: $id"
		else
			echo "input trace golden FAILED: $id"; rm -f "$T"; exit 1
		fi
	done < test/golden/input_trace_sha1.txt
	rm -f "$T"
else
	echo "skipped (needs ./umhost built with the ROM's generated code)"
fi

echo "== tree guard"
scripts/hooks/pre-commit --all

echo "== check.sh: all green"
