#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Generate the One True Awk parser and table on the host, then cross-compile awk."""
from pathlib import Path
import subprocess
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "_local"))
from local_port import build_port


def build(ctx):
    ctx.run(["bison", "-d", "awkgram.y"])
    ctx.run(["cc", "-O2", "maketab.c", "-o", "maketab"])
    with (ctx.source / "proctab.c").open("wb") as output:
        ctx.run(["./maketab", "awkgram.tab.h"], stdout=output)
    ctx.receipt["bison"] = ctx.run(["bison", "--version"], stdout=subprocess.PIPE,
                                    text=True).stdout.splitlines()[0]
    ctx.compile("awk", ["awkgram.tab.c", "b.c", "main.c", "parse.c", "proctab.c",
                        "tran.c", "lib.c", "run.c", "lex.c"], flags=["-std=gnu11"])
    ctx.license(ctx.source / "LICENSE")
    ctx.install(ctx.source / "awk.1", "usr/share/awk/awk.1")
    for name in ("sales.csv", "total.awk"):
        ctx.install(ctx.here / "samples" / name, "usr/share/awk/" + name)


if __name__ == "__main__":
    build_port(__file__, build)
