#!/bin/bash
# Shanghai: Triple Threat for the Casio Loopy
# Copyright (C) 2026 Derek Quenneville
# SPDX-License-Identifier: GPL-2.0-or-later
#
# Install the SuperH (SH-1) cross-compiler the ROM build needs: the
# Wonderful Toolchain's gcc-sh-elf package (https://wonderful.asie.pl/).
#
# Linux (x86-64 or AArch64; WSL2 on Windows counts): everything goes into
# ~/wonderful, which needs no root. Set WONDERFUL_TOOLCHAIN to install
# elsewhere (/opt/wonderful is the conventional system-wide location and
# needs root to write).
#
# macOS (Apple Silicon, macOS 26 or later -- the only Mac the toolchain
# supports): Wonderful's own installer is run, because it signs the
# binaries and only knows /opt/wonderful; it asks a couple of questions.
#
# Usage:
#   scripts/setup-toolchain.sh
#   WONDERFUL_TOOLCHAIN=/opt/wonderful scripts/setup-toolchain.sh   (Linux)
#
set -e

BOOTSTRAP_BASE="https://wonderful.asie.pl/bootstrap"
os="$(uname -s)"
arch="$(uname -m)"

case "$os" in
    Linux)
        WF="${WONDERFUL_TOOLCHAIN:-$HOME/wonderful}"
        case "$arch" in
            x86_64)          tarball="wf-bootstrap-x86_64.tar.gz" ;;
            aarch64|arm64)   tarball="wf-bootstrap-aarch64.tar.gz" ;;
            *) echo "No Wonderful Toolchain bootstrap for Linux/$arch." >&2; exit 1 ;;
        esac
        echo "Installing the Wonderful Toolchain into: $WF"
        # Bootstrap wf-pacman if it is not already there. It resolves its own
        # paths relative to the binary, so an unpacked-in-place install works.
        if [ ! -x "$WF/bin/wf-pacman" ]; then
            echo "==> Fetching bootstrap ($tarball)"
            mkdir -p "$WF"
            tmp="$(mktemp -d)"
            curl -fsSL -o "$tmp/wf-bootstrap.tar.gz" "$BOOTSTRAP_BASE/$tarball"
            tar xzf "$tmp/wf-bootstrap.tar.gz" -C "$WF"
            rm -rf "$tmp"
        else
            echo "==> wf-pacman already present, skipping bootstrap"
        fi
        ;;
    Darwin)
        WF="/opt/wonderful"
        if [ "$arch" != "arm64" ]; then
            echo "The Wonderful Toolchain supports Apple Silicon Macs only (found $arch)." >&2
            exit 1
        fi
        if [ ! -x "$WF/bin/wf-pacman" ]; then
            echo "==> Running Wonderful's installer (it will ask a few questions)"
            tmp="$(mktemp -d)"
            curl -fsSL -o "$tmp/wf-installer.sh" "$BOOTSTRAP_BASE/wf-installer.sh"
            chmod +x "$tmp/wf-installer.sh"
            "$tmp/wf-installer.sh"
            rm -rf "$tmp"
        else
            echo "==> wf-pacman already present in $WF"
        fi
        if [ ! -x "$WF/bin/wf-pacman" ]; then
            echo "ERROR: $WF/bin/wf-pacman not found after the installer ran." >&2
            exit 1
        fi
        ;;
    *)
        echo "Unsupported host '$os'. Linux, WSL2 on Windows, or an Apple Silicon Mac." >&2
        exit 1
        ;;
esac

export PATH="$WF/bin:$PATH"

echo "==> Syncing package databases"
wf-pacman -Syu --noconfirm

echo "==> Installing toolchain-gcc-sh-elf"
wf-pacman -S --noconfirm toolchain-gcc-sh-elf

CC="$WF/toolchain/gcc-sh-elf/bin/sh-elf-gcc"
if [ ! -x "$CC" ]; then
    echo "ERROR: expected compiler not found at $CC" >&2
    exit 1
fi

echo
echo "Installed:"
"$CC" --version | head -1
echo
echo "Now build with:"
echo "  scripts/build.sh"
echo "(it finds the toolchain in $WF on its own; the disc goes in ../saturn or"
echo " wherever SHANGHAI_SATURN_DIR points -- see README.md, Getting started)"
