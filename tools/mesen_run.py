#!/usr/bin/env python3
# Umihara Kawase for the Casio Loopy
# Copyright (C) 2026 Derek Quenneville
# SPDX-License-Identifier: GPL-2.0-or-later
"""Run a Lua script against the SNES original in Mesen 2's headless test
runner, and turn its tagged output into files.

Mesen's Lua sandbox has no io/os, so scripts (built on mesen/umlib.lua,
which this prepends) print tagged lines instead:

  @@OUT <path>\t<text>     appended as a line to <ref>/<path>
  @@PNG <path>\t<base64>   written to <screenshots>/<path>
  @@END <code>             informational

Other lines are echoed. <ref> is ../ref and <screenshots> ../screenshots
beside the repository. Verification tooling only: results from here check a
value that came from the ROM's code; they are never the source of one.

  python tools/mesen_run.py mesen/script.lua [--timeout S] [--mesen PATH]
                            [--rom PATH] [-- script args via UM_ARGS]

Exit status is Mesen's (the script's emu.stop code), or 124 on timeout.
"""
import argparse
import base64
import os
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.normpath(os.path.join(HERE, ".."))
TOP = os.path.normpath(os.path.join(REPO, ".."))

sys.path.insert(0, HERE)
import sfc  # noqa: E402


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("script")
    ap.add_argument("--timeout", type=float, default=600)
    ap.add_argument("--mesen", default=os.environ.get(
        "MESEN_PATH", os.path.join(TOP, "mesen", "Mesen.exe")))
    ap.add_argument("--rom")
    ap.add_argument("--ref", default=os.path.join(TOP, "ref"))
    ap.add_argument("--shots", default=os.path.join(TOP, "screenshots"))
    ap.add_argument("--define", action="append", default=[],
                    help="NAME=VALUE, set as a Lua global before the script")
    ap.add_argument("--define-file", action="append", default=[],
                    help="NAME=PATH: the file's text (one line, e.g. a base64 save "
                         "state from a previous segment) as a Lua string global")
    ap.add_argument("--mesen-arg", action="append", default=[],
                    help="extra argument for Mesen itself, e.g. a setting override "
                         "(repeatable)")
    args = ap.parse_args()

    rom = args.rom or sfc.require().path
    lib = open(os.path.join(REPO, "mesen", "umlib.lua"), encoding="utf-8").read()
    body = open(args.script, encoding="utf-8").read()
    defs = []
    for d in args.define:
        k, v = d.split("=", 1)
        defs.append(f"{k} = {v!r}" if not v.lstrip("-").isdigit() else f"{k} = {v}")
    for d in args.define_file:
        k, p = d.split("=", 1)
        text = open(p, encoding="ascii").read().strip()
        defs.append(f'{k} = "{text}"')   # base64 or other quote-free text
    fd, combined = tempfile.mkstemp(suffix=".lua")
    with os.fdopen(fd, "w", encoding="utf-8", newline="\n") as f:
        f.write("\n".join(defs) + "\n" + lib + "\n" + body + "\n")

    opened = {}
    code = 0
    try:
        p = subprocess.Popen([args.mesen, "--testrunner", combined, rom] + args.mesen_arg,
                             stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                             text=True, encoding="utf-8", errors="replace")
        try:
            out, _ = p.communicate(timeout=args.timeout)
            code = p.returncode
        except subprocess.TimeoutExpired:
            p.kill()
            out, _ = p.communicate()
            code = 124
            print("mesen_run: timeout", file=sys.stderr)
        for line in out.splitlines():
            if line.startswith("@@OUT "):
                path, _, text = line[6:].partition("\t")
                full = os.path.join(args.ref, path)
                if full not in opened:
                    os.makedirs(os.path.dirname(full), exist_ok=True)
                    opened[full] = open(full, "w", encoding="utf-8", newline="\n")
                opened[full].write(text + "\n")
            elif line.startswith("@@PNG "):
                path, _, b64 = line[6:].partition("\t")
                full = os.path.join(args.shots, path)
                os.makedirs(os.path.dirname(full), exist_ok=True)
                with open(full, "wb") as f:
                    f.write(base64.b64decode(b64))
                print(f"shot {full}")
            elif line.startswith("@@END "):
                pass
            else:
                print(line)
    finally:
        for f in opened.values():
            f.close()
        os.unlink(combined)
    for full in opened:
        print(f"wrote {full}")
    sys.exit(code)


if __name__ == "__main__":
    main()
