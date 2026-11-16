#!/bin/bash
# Umihara Kawase for the Casio Loopy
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
#
set -e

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
        rsync -a --exclude obj/ --exclude build/ --exclude '.git/' \
              "$SRC/" "$WORK/"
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
