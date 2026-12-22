#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Build the unprivileged numeric utilities from BSD Games."""
from pathlib import Path
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "_local"))
from local_port import build_port


def build(ctx):
    src = ctx.source
    flags = ["-std=gnu11", "-D_GNU_SOURCE", "-Dlint", "-DNO_SETGID", "-Iprimes"]
    table = ctx.objects([src / "primes/pr_tbl.c"], flags=flags)
    extras = {"factor": table, "primes": [*table, src / "primes/pattern.c"], "number": []}
    files = ["primes/primes.h", "primes/pr_tbl.c", "primes/pattern.c"]
    for command, objects in extras.items():
        main = f"{command}/{command}.c"
        files.append(main)
        ctx.compile(command, [src / main, *objects], flags=flags)
        ctx.install(src / command / (command + ".6"), f"usr/share/man/man6/{command}.6")

    ctx.license(src / "COPYING")
    notices = ctx.work / "notices.txt"
    with notices.open("wb") as stream:
        for filename in files:
            text = (src / filename).read_bytes()
            end = text.index(b"*/", text.index(b"Copyright (c)")) + 2
            stream.write(filename.encode() + b"\n" + text[:end] + b"\n\n")
    ctx.license(notices)


if __name__ == "__main__":
    build_port(__file__, build)
