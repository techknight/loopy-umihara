#!/bin/bash
# Umihara Kawase for the Casio Loopy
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

echo "== tree guard"
scripts/hooks/pre-commit --all

echo "== check.sh: all green"
