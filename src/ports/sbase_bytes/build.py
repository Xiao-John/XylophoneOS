#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Build the upstream sbase byte processing commands and their rune helpers."""
from pathlib import Path
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "_local"))
from local_port import build_port


commands = ("od", "strings", "cksum", "split")
libutil = (
    "ealloc", "eprintf", "fshut", "parseoffset", "reallocarray",
    "strlcpy", "strtonum",
)
libutf = ("fgetrune", "fputrune", "iscntrlrune", "isprintrune", "rune", "runetype")


def build(ctx):
    src = ctx.source
    flags = ["-std=c99", "-D_FILE_OFFSET_BITS=64"]
    sources = [src / "libutil" / (name + ".c") for name in libutil]
    sources.extend(src / "libutf" / (name + ".c") for name in libutf)
    objects = ctx.objects(sources, flags=flags)
    for name in commands:
        ctx.compile(name, [src / (name + ".c"), *objects], flags=flags)
        ctx.install(src / (name + ".1"), f"usr/share/man/man1/{name}.1")
    # A 16-byte record with a format marker and two NUL-terminated labels.
    sample = ctx.work / "labels.bin"
    sample.write_bytes(b"XOS1\x00mango\x00lime\x00")
    ctx.install(sample, "usr/share/sbase_bytes/labels.bin")
    ctx.license(src / "LICENSE")
    notices = ctx.work / "notices.txt"
    with notices.open("wb") as out:
        for path in [src / "arg.h", src / "queue.h", src / "utf.h",
                     src / "libutf/runetype.h", *sources]:
            header = path.read_bytes().split(b"\n#", 1)[0].strip()
            if b"Copyright" in header or path.name == "arg.h":
                out.write(path.relative_to(src).as_posix().encode() + b"\n" + header + b"\n\n")
    ctx.license(notices)


if __name__ == "__main__":
    build_port(__file__, build)
