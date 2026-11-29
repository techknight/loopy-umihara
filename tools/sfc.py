# Umihara Kawase for the Casio Loopy
# Copyright (C) 2026 Derek Quenneville
# SPDX-License-Identifier: GPL-2.0-or-later
"""Hash-gated access to the user-supplied SNES ROM image.

The ROM is not part of this repository and never may be. Everything that
reads it goes through this module, which identifies the image strictly by
SHA-1 -- a wrong or modified image is refused with a message naming exactly
what is needed, rather than producing silently wrong assets.

The known image is 1 MB unheadered LoROM (map mode $30, FastROM). A 512-byte
copier header is detected and stripped so headered dumps also work.

Search order: $UM_SNES_DIR, then ../resources beside the repository.
"""

from __future__ import annotations

import hashlib
import os
import sys
from dataclasses import dataclass

ROM_JP = "jp"

KNOWN = {
    "c4da5c1aaf998f0c7114adff0436246728a2139e": (ROM_JP, "Umihara Kawase (Japan)"),
}

ROM_SIZE = 1024 * 1024
COPIER_HEADER = 512

HERE = os.path.dirname(os.path.abspath(__file__))
DEFAULT_DIR = os.path.normpath(os.path.join(HERE, "..", "..", "resources"))


@dataclass
class Rom:
    kind: str
    name: str
    path: str
    data: bytes  # unheadered image, 1 MB

    @staticmethod
    def lorom(addr: int) -> int:
        """SNES LoROM address (bank:offset as a 24-bit value) -> file offset."""
        bank = (addr >> 16) & 0xFF
        offs = addr & 0xFFFF
        if offs < 0x8000 or (bank & 0x7F) >= 0x40:
            raise ValueError(f"not a LoROM ROM address: {addr:#08x}")
        return ((bank & 0x7F) * 0x8000) + (offs - 0x8000)

    def read(self, file_offset: int, length: int) -> bytes:
        return self.data[file_offset:file_offset + length]

    def read_lorom(self, addr: int, length: int) -> bytes:
        return self.read(self.lorom(addr), length)


def _identify(path: str) -> Rom | None:
    try:
        if os.path.getsize(path) not in (ROM_SIZE, ROM_SIZE + COPIER_HEADER):
            return None
        with open(path, "rb") as f:
            data = f.read()
    except OSError:
        return None
    if len(data) == ROM_SIZE + COPIER_HEADER:
        data = data[COPIER_HEADER:]
    entry = KNOWN.get(hashlib.sha1(data).hexdigest())
    if entry is None:
        return None
    kind, name = entry
    return Rom(kind=kind, name=name, path=path, data=data)


def find_roms(search_dir: str) -> dict[str, Rom]:
    found: dict[str, Rom] = {}
    for dirpath, _dirnames, filenames in os.walk(search_dir):
        for fn in filenames:
            if not fn.lower().endswith((".sfc", ".smc", ".bin", ".rom")):
                continue
            rom = _identify(os.path.join(dirpath, fn))
            if rom is not None and rom.kind not in found:
                found[rom.kind] = rom
    return found


def require(search_dir: str | None = None) -> Rom:
    """The ROM image, or exit naming what is needed."""
    search_dir = search_dir or os.environ.get("UM_SNES_DIR") or DEFAULT_DIR
    rom = find_roms(search_dir).get(ROM_JP)
    if rom is None:
        name = KNOWN[next(iter(KNOWN))][1]
        sys.exit(f'sfc: needs "{name}" (SHA-1 {next(iter(KNOWN))}), not found '
                 f"in '{search_dir}'. Images are identified by SHA-1, not "
                 f"filename. Set UM_SNES_DIR to the directory holding your "
                 f"ROM dump.")
    return rom


if __name__ == "__main__":
    # sfc.py [--path] [DIR]: --path prints only the image's path (scripts)
    args = sys.argv[1:]
    only_path = "--path" in args
    args = [a for a in args if a != "--path"]
    rom = require(args[0] if args else None)
    print(rom.path if only_path else f"{rom.name} ({rom.kind}) at {rom.path}")
