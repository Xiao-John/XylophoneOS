#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Build unifdef using the release's distributed version.h."""
from pathlib import Path
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "_local"))
from local_port import build_port


def build(ctx):
    src = ctx.source
    ctx.compile("unifdef", [src / "unifdef.c"],
                flags=["-std=c11", "-DUNIFDEF_NEW_FILES_ONLY"])
    ctx.install(src / "unifdef.1", "usr/share/man/man1/unifdef.1")
    ctx.install(ctx.here / "example.h", "usr/share/unifdef/example.h")
    ctx.license(src / "COPYING")


if __name__ == "__main__":
    build_port(__file__, build)
