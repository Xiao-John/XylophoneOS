#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Build cal, expr and seq using the matching sbase utility library."""
from pathlib import Path
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "_local"))
from local_port import build_port


def build(ctx):
    src = ctx.source
    units = ["ealloc", "eprintf", "eregcomp", "estrtod", "fshut", "reallocarray",
             "strlcat", "strlcpy", "strtonum"]
    sources = [src / "libutil" / (unit + ".c") for unit in units]
    sources += [src / "libutf/rune.c", src / "libutf/utf.c"]
    flags = ["-std=c99", "-D_FILE_OFFSET_BITS=64"]
    objects = ctx.objects(sources, flags=flags)
    for name in ("cal", "expr", "seq"):
        ctx.compile(name, [src / (name + ".c"), *objects], flags=flags)
        ctx.install(src / (name + ".1"), f"usr/share/man/man1/{name}.1")
    ctx.license(src / "LICENSE")
    notices = ctx.work / "notices.txt"
    with notices.open("wb") as stream:
        for path in [src / "arg.h", src / "utf.h", *sources]:
            header = path.read_bytes().split(b"\n#", 1)[0].strip()
            if b"Copyright" in header or path.name == "arg.h":
                stream.write(path.relative_to(src).as_posix().encode() + b"\n" + header + b"\n\n")
    ctx.license(notices)


if __name__ == "__main__":
    build_port(__file__, build)
