#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Build Adam M. Costello's paragraph formatter from its five C modules."""
from pathlib import Path
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "_local"))
from local_port import build_port


def build(ctx):
    src = ctx.source
    modules = ("par.c", "buffer.c", "charset.c", "errmsg.c", "reformat.c")
    ctx.compile("par", [src / name for name in modules], flags=["-std=c89"])
    ctx.install(src / "par.1", "usr/share/man/man1/par.1")
    ctx.install(ctx.here / "note.txt", "usr/share/par/note.txt")
    ctx.license(src / "par.doc")


if __name__ == "__main__":
    build_port(__file__, build)
