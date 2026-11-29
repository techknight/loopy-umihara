# Umihara Kawase for the Casio Loopy
# Copyright (C) 2026 Derek Quenneville
# SPDX-License-Identifier: GPL-2.0-or-later
"""Shared helper of the docs/physics.md check scripts in tools/physcheck.

The ROM image is found and identified by tools/sfc.py (never copied, never
committed); everything a check needs from it is read here at run time.
"""
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
TOOLS = os.path.normpath(os.path.join(HERE, ".."))
REPO = os.path.normpath(os.path.join(TOOLS, ".."))
TOP = os.path.normpath(os.path.join(REPO, ".."))
if TOOLS not in sys.path:
    sys.path.insert(0, TOOLS)

import sfc  # noqa: E402

_rom = None


def rom():
    """The unheadered 1 MB image (bytes), via tools/sfc.py."""
    global _rom
    if _rom is None:
        _rom = sfc.require()
    return _rom.data


def rom_path():
    return sfc.require().path


def off(addr24):
    """LoROM SNES address -> file offset."""
    return sfc.Rom.lorom(addr24)


def rb(addr24):
    return rom()[off(addr24)]


def rw(addr24):
    return rb(addr24) | (rb(addr24 + 1) << 8)


def rbytes(addr24, n):
    o = off(addr24)
    return rom()[o:o + n]
