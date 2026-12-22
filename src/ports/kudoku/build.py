#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Build the C Kudoku solver from the pinned PLB snapshot."""
from pathlib import Path
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "_local"))
from local_port import build_port


def build(ctx):
    solver = ctx.source / "sudoku/sudoku_v1.c"
    ctx.compile("kudoku", [solver], flags=["-std=c99"])
    header, _ = solver.read_bytes().split(b"*/", 1)
    license_file = ctx.work / "license.txt"
    license_file.write_bytes(header + b"*/\n")
    ctx.license(license_file)


if __name__ == "__main__":
    build_port(__file__, build)
