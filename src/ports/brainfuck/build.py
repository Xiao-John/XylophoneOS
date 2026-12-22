#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Build Chen QingYu's bf command with its examples and an XOS exercise."""
from pathlib import Path
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "_local"))
from local_port import build_port


def build(ctx):
    ctx.compile("bf", [ctx.source / "bf.c"], flags=["-std=c11"])
    ctx.license(ctx.source / "license")
    for name in ("hello.bf", "test.bf", "readme.md"):
        ctx.install(ctx.source / name, "usr/share/brainfuck/" + name)
    ctx.install(ctx.here / "xos.bf", "usr/share/brainfuck/xos.bf")


if __name__ == "__main__":
    build_port(__file__, build)
