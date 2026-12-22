#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Build the BSD line-printer banner with the original embedded glyphs."""
from pathlib import Path
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "_local"))
from local_port import build_port


def build(ctx):
    source = ctx.source / "banner/banner.c"
    ctx.compile("banner", [source], flags=["-std=gnu11", "-D_GNU_SOURCE", "-Dlint", "-DNO_SETGID"])
    ctx.install(ctx.source / "banner/banner.6", "usr/share/man/man6/banner.6")
    ctx.license(ctx.source / "COPYING")
    notices = ctx.work / "notices.txt"
    notices.write_bytes(source.read_bytes().split(b"#include", 1)[0])
    ctx.license(notices)


if __name__ == "__main__":
    build_port(__file__, build)
