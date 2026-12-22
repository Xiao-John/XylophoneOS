#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Build the bzip2 CLI and libbz2 together from the locked upstream archive."""
from pathlib import Path
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "_local"))
from local_port import build_port


def build(ctx):
    src = ctx.source
    units = ("bzip2", "blocksort", "huffman", "crctable", "randtable",
             "compress", "decompress", "bzlib")
    ctx.compile("bzip2", [src / (unit + ".c") for unit in units],
                flags=["-std=c99", "-D_FILE_OFFSET_BITS=64"])
    ctx.license(src / "LICENSE")
    ctx.license(src / "README")


if __name__ == "__main__":
    build_port(__file__, build)
