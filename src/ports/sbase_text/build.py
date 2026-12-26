#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Build six independent sbase CLIs with the upstream text and rune helpers."""
from pathlib import Path
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "_local"))
from local_port import build_port


commands = ("grep", "sort", "uniq", "cut", "sed", "rev")
libutil = (
    "ealloc", "eprintf", "eregcomp", "fshut", "getlines", "linecmp", "memmem",
    "reallocarray", "strcasestr", "strlcat", "strtonum", "unescape",
)
libutf = (
    "isalnumrune", "isalpharune", "isblankrune", "iscntrlrune", "isdigitrune",
    "isprintrune", "isspacerune", "lowerrune", "rune", "runetype", "utf",
)


def build(ctx):
    src = ctx.source
    flags = ["-std=c99", "-D_FILE_OFFSET_BITS=64"]
    sources = [src / "libutil" / (name + ".c") for name in libutil]
    sources.extend(src / "libutf" / (name + ".c") for name in libutf)
    objects = ctx.objects(sources, flags=flags)
    for name in commands:
        ctx.compile(name, [src / (name + ".c"), *objects], flags=flags)
        ctx.install(src / (name + ".1"), f"usr/share/man/man1/{name}.1")
    ctx.install(ctx.here / "fruit.csv", "usr/share/sbase_text/fruit.csv")
    ctx.license(src / "LICENSE")

    # Keep the separate file-level notices for BSD, ISC and MIT code.
    notices = ctx.work / "notices.txt"
    with notices.open("wb") as output:
        for path in [src / "arg.h", src / "queue.h", src / "utf.h",
                     src / "libutf/runetype.h", *sources]:
            header = path.read_bytes().split(b"\n#", 1)[0].strip()
            if b"Copyright" in header or path.name == "arg.h":
                output.write(path.relative_to(src).as_posix().encode() + b"\n" + header + b"\n\n")
    ctx.license(notices)


if __name__ == "__main__":
    build_port(__file__, build)
