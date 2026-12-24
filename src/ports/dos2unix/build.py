#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Build both upstream converters for plain text, using version.mk metadata."""
from pathlib import Path
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "_local"))
from local_port import build_port


def build(ctx):
    src = ctx.source
    flags = ["-std=c11", "-U_GNU_SOURCE", "-DDEBUG=0", "-DNO_CHMOD", "-DNO_CHOWN",
             "-DD2U_CONTENT_ONLY", '-DVER_REVISION="7.5.8"', '-DVER_DATE="2026-12-09"',
             '-DVER_AUTHOR="Erwin Waterlander"']
    common = ctx.objects([src / "common.c", src / "querycp.c"], flags=flags)
    for name in ("dos2unix", "unix2dos"):
        ctx.compile(name, [src / (name + ".c"), *common], flags=flags)
    sample = ctx.work / "dos.txt"
    sample.write_bytes(b"north\r\nsouth\r\n")
    ctx.install(sample, "usr/share/dos2unix/dos.txt")
    ctx.install(src / "man/man1/dos2unix.1", "usr/share/man/man1/dos2unix.1")
    ctx.license(src / "COPYING.txt")


if __name__ == "__main__":
    build_port(__file__, build)
