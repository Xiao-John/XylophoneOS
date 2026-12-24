#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Build upstream qoiconv with its PNG-only stb decoder."""
from pathlib import Path
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "_local"))
from local_port import build_port


def build(ctx):
    src = ctx.source
    ctx.receipt["input"]["commit"] = ctx.lock["commit"]
    ctx.receipt["stb_commit"] = ctx.lock["stb_commit"]
    ctx.compile("qoiconv", [src / "qoiconv.c"],
                flags=["-std=c99", "-DSTBI_NO_SIMD", "-I", str(src / "stb")])
    ctx.license(src / "LICENSE")
    ctx.license(src / "stb/LICENSE", "stb/LICENSE")
    notice = ctx.work / "notice.txt"
    notice.write_text("qoi.h and qoiconv.c\nCopyright (c) 2021, Dominic Szablewski - https://phoboslab.org\n")
    ctx.license(notice)


if __name__ == "__main__":
    build_port(__file__, build)
