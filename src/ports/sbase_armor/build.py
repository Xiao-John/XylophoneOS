#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Build the two sbase attachment conversion commands."""
from pathlib import Path
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "_local"))
from local_port import build_port


def build(ctx):
    src = ctx.source
    lib = src / "libutil"
    flags = ["-std=c11", "-D_FILE_OFFSET_BITS=64"]
    common = ctx.objects([lib / "eprintf.c", lib / "fshut.c"], flags=flags)
    ctx.compile("uuencode", [src / "uuencode.c", *common], flags=flags)
    ctx.compile("uudecode", [src / "uudecode.c", lib / "mode.c", *common], flags=flags)
    for name in ("uuencode.1", "uudecode.1"):
        ctx.install(src / name, "usr/share/man/man1/" + name)
    sample = ctx.work / "sample.bin"
    sample.write_bytes(b"\x00\xffXOS\x80\x05\x17\r\n")
    ctx.install(sample, "usr/share/sbase_armor/sample.bin")
    ctx.license(src / "LICENSE")
    notice = ctx.work / "arg.txt"
    notice.write_bytes((src / "arg.h").read_bytes().split(b"\n#", 1)[0])
    ctx.license(notice)


if __name__ == "__main__":
    build_port(__file__, build)
