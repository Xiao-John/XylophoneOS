#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Build the standalone tinyxxd converter from the upstream C99 source."""
from pathlib import Path
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "_local"))
from local_port import build_port


def build(ctx):
    ctx.compile("tinyxxd", ["main.c"], flags=["-std=c99", "-Werror=frame-larger-than=32768"])
    ctx.license(ctx.source / "LICENSE")
    ctx.license(ctx.source / "AUTHORS.md")


if __name__ == "__main__":
    build_port(__file__, build)
