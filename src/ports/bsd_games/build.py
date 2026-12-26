#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Build the BSD Games character converters with two tiny sample files."""
from pathlib import Path
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "_local"))
from local_port import build_port


def build(ctx):
    src = ctx.source
    flags = ["-std=gnu11", "-D_GNU_SOURCE", "-Dlint", "-DNO_SETGID"]
    notices = ctx.work / "notices.txt"
    with notices.open("wb") as stream:
        for name in ("morse", "ppt", "bcd", "pig"):
            filename = f"{name}/{name}.c"
            ctx.compile(name, [src / filename], flags=flags)
            text = (src / filename).read_bytes()
            end = text.index(b"*/", text.index(b"Copyright (c)")) + 2
            stream.write(filename.encode() + b"\n" + text[:end] + b"\n\n")
    ctx.license(src / "COPYING")
    ctx.license(notices)

    # bcd.6 also documents ppt and morse.
    for name in ("bcd", "pig"):
        ctx.install(src / name / (name + ".6"), f"usr/share/man/man6/{name}.6")
    for filename in ("words.txt", "tape.txt"):
        ctx.install(ctx.here / filename, "usr/share/bsd_games/" + filename)


if __name__ == "__main__":
    build_port(__file__, build)
