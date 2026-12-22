#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Build tree on XOS with numeric owner IDs and the SDK's strverscmp."""
from pathlib import Path
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "_local"))
from local_port import build_port


def build(ctx):
    src = ctx.source
    ctx.features.add("directories")
    # tree.h defines _GNU_SOURCE itself. glibc already provides strverscmp.
    sources = (
        "color.c", "file.c", "filter.c", "hash.c", "html.c", "info.c",
        "json.c", "list.c", "tree.c", "unix.c", "util.c", "xml.c",
    )
    ctx.compile("tree", [src / name for name in sources], flags=[
        "-std=c11", "-U_GNU_SOURCE", "-DLARGEFILE_SOURCE",
        "-D_FILE_OFFSET_BITS=64", "-DTREE_NUMERIC_IDS",
    ])
    ctx.install(src / "doc/tree.1", "usr/share/tree/doc/tree.1")
    ctx.install(src / "doc/xml.dtd", "usr/share/tree/doc/xml.dtd")
    ctx.license(src / "LICENSE")
    ctx.license(src / "README")


if __name__ == "__main__":
    build_port(__file__, build)
