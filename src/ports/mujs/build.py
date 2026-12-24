#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Compile both upstream MuJS front ends against one local engine object."""
from pathlib import Path
import re
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "_local"))
from local_port import build_port


def build(ctx):
    src = ctx.source
    flags = ["-std=gnu11", "-Os"]
    engine = ctx.objects([src / "one.c"], flags=flags)
    for binary, unit in (("mujs", "main.c"), ("mujs-pp", "pp.c")):
        ctx.compile(binary, [src / unit, *engine], flags=flags)
    ctx.install(ctx.here / "transpose.js", "usr/share/mujs/transpose.js")
    ctx.license(src / "COPYING")
    ctx.license(src / "AUTHORS")
    notices = ctx.work / "notices.txt"
    with notices.open("w") as output:
        for unit in ("utf.c", "utf.h", "jsdtoa.c"):
            for text in re.findall(r"/\*.*?\*/", (src / unit).read_text(), re.S):
                if "Copyright" in text:
                    output.write(unit + "\n" + text + "\n\n")
    ctx.license(notices)


if __name__ == "__main__":
    build_port(__file__, build)
