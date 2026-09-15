#!/bin/bash
# Shanghai: Triple Threat for the Casio Loopy
# Copyright (C) 2026 Derek Quenneville
# SPDX-License-Identifier: GPL-2.0-or-later
#
# Launch LoopyMSE with a ROM, from WSL (via Windows interop) or Linux.
#
# LoopyMSE and the Casio Loopy BIOS are not part of this repository. Set
# LOOPYMSE_PATH to a folder containing LoopyMSE.exe (or LoopyMSE) with its
# loopymse.ini naming the BIOS images; the default is ../emu beside this
# repository.
#
# Usage: scripts/run-emu.sh LoopyShanghai.bin
#
set -e

ROM="${1:?usage: run-emu.sh <rom.bin>}"
HERE="$(cd "$(dirname "$0")/.." && pwd)"
DIR="${LOOPYMSE_PATH:-$HERE/../emu}"

if [ ! -d "$DIR" ]; then
    echo "LOOPYMSE_PATH '$DIR' not found" >&2
    exit 1
fi

ROM_ABS="$(realpath "$ROM")"
cd "$DIR"

if [ -f ./LoopyMSE.exe ]; then
    exec ./LoopyMSE.exe "$(wslpath -w "$ROM_ABS" 2>/dev/null || echo "$ROM_ABS")"
elif [ -x ./LoopyMSE ]; then
    exec ./LoopyMSE "$ROM_ABS"
else
    echo "No emulator executable found in $DIR" >&2
    exit 1
fi
