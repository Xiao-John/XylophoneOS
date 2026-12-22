#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Build the upstream Brotli CLI with its static encoder and decoder."""
from pathlib import Path
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "_local"))
from local_port import build_port


def build(ctx):
    src = ctx.source / "c"
    # These are the same three source groups as the upstream CMake targets.
    units = [src / "tools/brotli.c"]
    for group in ("common", "dec", "enc"):
        units.extend(sorted((src / group).rglob("*.c")))
    ctx.compile("brotli", units, flags=["-std=c99", "-I", str(src / "include")])
    ctx.license(ctx.source / "LICENSE")


if __name__ == "__main__":
    build_port(__file__, build)
