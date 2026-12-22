#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Build the upstream minimp3 command-line decoder with scalar math."""
from pathlib import Path
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "_local"))
from local_port import build_port


def build(ctx):
    ctx.receipt["input"]["commit"] = ctx.lock["commit"]
    ctx.compile("minimp3", [ctx.source / "minimp3_test.c"], flags=[
        "-std=c99", "-DMINIMP3_NO_SIMD", "-ffp-contract=off", "-fno-strict-aliasing",
    ])
    ctx.license(ctx.source / "LICENSE")


if __name__ == "__main__":
    build_port(__file__, build)
