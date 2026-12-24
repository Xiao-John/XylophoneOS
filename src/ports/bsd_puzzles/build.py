#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Build the lunar phase calculator and letter rotation puzzle from BSD Games."""
from pathlib import Path
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "_local"))
from local_port import build_port


def build(ctx):
    flags = ["-std=gnu11", "-D_GNU_SOURCE", "-Dlint", "-DNO_SETGID"]
    notices = ctx.work / "notices.txt"
    with notices.open("wb") as stream:
        for name in ("pom", "caesar"):
            filename = f"{name}/{name}.c"
            ctx.compile(name, [ctx.source / filename], flags=flags)
            text = (ctx.source / filename).read_bytes()
            end = text.index(b"*/", text.index(b"Copyright (c)")) + 2
            stream.write(filename.encode() + b"\n" + text[:end] + b"\n\n")
            ctx.install(ctx.source / name / (name + ".6"), f"usr/share/man/man6/{name}.6")
    ctx.license(ctx.source / "COPYING")
    ctx.license(notices)


if __name__ == "__main__":
    build_port(__file__, build)
