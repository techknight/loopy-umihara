#!/bin/bash
# Umihara Kawase for the Casio Loopy
# Copyright (C) 2026 Derek Quenneville
# SPDX-License-Identifier: GPL-2.0-or-later
#
# Build the ROM.
#
# Locates the Wonderful Toolchain in either of the two places it normally
# lives, then builds. When the source tree is on a Windows drive (/mnt/...),
# the build runs against a WSL-native copy instead: drvfs is slow enough
# that copying the tree is still faster than compiling on it.
#
# Usage: scripts/build.sh [make args...]
#   With no arguments (or only UM_SNES_DIR=, WONDERFUL_TOOLCHAIN= or -jN,
#   which say where things are or how fast to build rather than what) it is
#   a release build: it also files the ROMs under release/.
#
set -e

RELEASE=1
for a in "$@"; do
    case "$a" in
        UM_SNES_DIR=*|WONDERFUL_TOOLCHAIN=*|-j*) ;;
        *) RELEASE=0 ;;
    esac
done

for d in /opt/wonderful "$HOME/wonderful"; do
    if [ -x "$d/toolchain/gcc-sh-elf/bin/sh-elf-gcc" ]; then
        WF="$d"
        break
    fi
done

if [ -z "$WF" ]; then
    echo "Wonderful Toolchain not found in /opt/wonderful or \$HOME/wonderful." >&2
    echo "Run scripts/setup-toolchain.sh first." >&2
    exit 1
fi

SRC="$(cd "$(dirname "$0")/.." && pwd)"
MAKE="$(command -v gmake || command -v make)"

# The ROM's directory, made absolute so the extractor finds it from the
# WSL-native work copy too.
export UM_SNES_DIR="$(realpath "${UM_SNES_DIR:-$SRC/../resources}")"

# Extract from the ROM first, here in the source tree.
"$MAKE" -C "$SRC" gen "$@"

case "$SRC" in
    /mnt/*)
        WORK="$HOME/.cache/loopy-umihara-build"
        mkdir -p "$WORK"
        # Not --delete: obj/ lives here and keeps the build incremental.
        rsync -a --exclude obj/ --exclude build/ --exclude release/ \
              --exclude '.git/' "$SRC/" "$WORK/"
        # The generated code exactly: a generation with fewer chunks must not
        # leave the old recomp_NNN.c files to be compiled (and dropped by
        # --gc-sections) every build.
        rsync -a --delete "$SRC/src/um_gen/" "$WORK/src/um_gen/"
        "$MAKE" -C "$WORK" WONDERFUL_TOOLCHAIN="$WF" "$@"
        for f in LoopyUmihara.bin LoopyUmihara-byteswapped.bin LoopyUmihara.elf; do
            [ -f "$WORK/$f" ] && cp "$WORK/$f" "$SRC/$f"
        done
        ;;
    *)
        "$MAKE" -C "$SRC" WONDERFUL_TOOLCHAIN="$WF" "$@"
        ;;
esac

[ "$RELEASE" = 1 ] || exit 0

# A release build files its ROM under release/ by the No-Intro convention:
# the native image, and the byteswapped (little-endian) one of the same name
# in release/LittleEndian-for-MAME/. The version is the newest v* tag
# reachable from HEAD; in a tree with no history (GitHub's zip download) the
# tag git archive wrote into tools/um_version_archive.txt; v0.0 when neither
# says. The Makefile rebuilds whatever a change of switches touches
# (obj/.flags), so a test build's objects never reach a release.
valid() { [[ "$1" =~ ^v[0-9]+(\.[0-9]+)*$ ]]; }
VER="$(git -c safe.directory='*' -C "$SRC" describe --tags --abbrev=0 \
       --match 'v[0-9]*' 2>/dev/null || true)"
valid "$VER" || VER="$(tr -d '[:space:]' < "$SRC/tools/um_version_archive.txt")"
valid "$VER" || VER=v0.0
TITLE="Umihara Kawase (Japan)"
NAME="$TITLE ($VER) (Aftermarket) (Unl).bin"
LE="$SRC/release/LittleEndian-for-MAME"
mkdir -p "$LE"
# An older version's copies go, so the folder holds one.
rm -f "$SRC/release/$TITLE (v"*") (Aftermarket) (Unl).bin" \
      "$LE/$TITLE (v"*") (Aftermarket) (Unl).bin"
cp "$SRC/LoopyUmihara.bin" "$SRC/release/$NAME"
cp "$SRC/LoopyUmihara-byteswapped.bin" "$LE/$NAME"
echo "release/$NAME (and release/LittleEndian-for-MAME/)"
