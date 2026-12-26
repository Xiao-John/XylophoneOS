#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Build the two upstream MiniZip commands against the accompanying zlib."""
from pathlib import Path
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "_local"))
from local_port import build_port


def build(ctx):
    ctx.features.add("directories")
    folder = ctx.source / "contrib/minizip"
    flags = ["-std=gnu11", "-I.", "-DMINIZIP_FOPEN_NO_64", "-DDYNAMIC_CRC_TABLE"]
    units = "adler32 crc32 deflate inffast inflate inftrees trees zutil".split()
    objects = ctx.objects([name + ".c" for name in units] + [folder / "ioapi.c"], flags=flags)
    for name, library in (("minizip", "zip"), ("miniunz", "unzip")):
        ctx.compile(name, [folder / (name + ".c"), folder / (library + ".c"), *objects], flags=flags)
    ctx.license(ctx.source / "LICENSE")
    ctx.license(folder / "MiniZip64_info.txt")
    ctx.license(folder / "LICENSE.Info-Zip")
    ctx.install(folder / "minizip.1", "usr/share/minizip/minizip.1")
    ctx.install(folder / "miniunzip.1", "usr/share/minizip/miniunz.1")


if __name__ == "__main__":
    build_port(__file__, build)
