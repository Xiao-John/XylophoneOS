#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Build the upstream sbase table and ordering commands and their rune helpers."""
from pathlib import Path
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "_local"))
from local_port import build_port


commands = ("paste", "join", "tsort")
libutil = (
    "ealloc", "eprintf", "fshut", "memmem", "reallocarray",
    "strtonum", "unescape",
)
libutf = ("fgetrune", "fputrune", "rune", "utf", "utftorunestr")


def build(ctx):
    src = ctx.source
    flags = ["-std=c99", "-D_FILE_OFFSET_BITS=64"]
    sources = [src / "libutil" / (name + ".c") for name in libutil]
    sources.extend(src / "libutf" / (name + ".c") for name in libutf)
    objects = ctx.objects(sources, flags=flags)
    for name in commands:
        ctx.compile(name, [src / (name + ".c"), *objects], flags=flags)
        ctx.install(src / (name + ".1"), f"usr/share/man/man1/{name}.1")
    for name in ("items.txt", "sold.txt", "steps.txt", "cycle.txt"):
        ctx.install(ctx.here / name, f"usr/share/sbase_tables/{name}")
    ctx.license(src / "LICENSE")
    notices = ctx.work / "notices.txt"
    with notices.open("wb") as out:
        for path in [src / "arg.h", src / "utf.h", *sources]:
            header = path.read_bytes().split(b"\n#", 1)[0].strip()
            if b"Copyright" in header or path.name == "arg.h":
                out.write(path.relative_to(src).as_posix().encode() + b"\n" + header + b"\n\n")
    ctx.license(notices)


if __name__ == "__main__":
    build_port(__file__, build)
