#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Build the native CLI from the generated Pikchr source shipped in Fossil."""
from pathlib import Path
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "_local"))
from local_port import build_port


def build(ctx):
    source = ctx.source / "pikchr.c"
    ctx.compile("pikchr", [source], flags=["-std=c11", "-DPIKCHR_SHELL"])
    for name in ("demo.pikchr", "broken.pikchr"):
        ctx.install(ctx.here / name, "usr/share/pikchr/" + name)
    # Both upstream license notices are embedded in the generated translation unit.
    lines = source.read_bytes().splitlines()
    notices = ctx.work / "LICENSE"
    with notices.open("wb") as out:
        for title, notice in ((b"Pikchr", lines[43:49]), (b"Lemon", lines[4:12])):
            out.write(title + b"\n")
            for line in notice:
                out.write(line.removeprefix(b"**").removeprefix(b" ") + b"\n")
            out.write(b"\n")
    ctx.license(notices)


if __name__ == "__main__":
    build_port(__file__, build)
