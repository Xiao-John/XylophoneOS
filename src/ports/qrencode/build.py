#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Build the qrencode CLI with its upstream single-threaded, PNG-free library."""
from pathlib import Path
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "_local"))
from local_port import build_port


def build(ctx):
    version = ctx.lock["version"]
    major, minor, micro = version.split(".")
    sources = ["qrenc.c", "qrencode.c", "qrinput.c", "bitstream.c", "qrspec.c",
               "rsecc.c", "split.c", "mask.c", "mqrspec.c", "mmask.c"]
    ctx.compile("qrencode", sources, flags=[
        "-std=gnu11", "-DHAVE_STRDUP=1", "-DSTATIC_IN_RELEASE=static",
        "-DHAVE_PNG=0", "-DHAVE_LIBPTHREAD=0", f'-DVERSION="{version}"',
        f"-DMAJOR_VERSION={major}", f"-DMINOR_VERSION={minor}", f"-DMICRO_VERSION={micro}",
    ])
    ctx.license(ctx.source / "COPYING")
    notices = ctx.work / "notices.txt"
    with notices.open("wb") as out:
        for name in sources:
            header, _ = (ctx.source / name).read_bytes().split(b"*/", 1)
            out.write(name.encode() + b"\n" + header + b"*/\n\n")
    ctx.license(notices)


if __name__ == "__main__":
    build_port(__file__, build)
