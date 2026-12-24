#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Build GIFLIB file utilities with the common library and utility objects."""
from pathlib import Path
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "_local"))
from local_port import build_port, require, sha_file


def build(ctx):
    src = ctx.source
    require(sha_file(src / "COPYING") == ctx.lock["license_sha256"], "GIFLIB license mismatch")
    # SOURCES and USOURCES from the release Makefile.
    units = """
        dgif_lib egif_lib gifalloc gif_err gif_font gif_hash openbsd-reallocarray
        qprintf quantize getarg
    """
    flags = ["-std=c99"]
    objects = ctx.objects([src / (unit + ".c") for unit in units.split()], flags=flags)
    for name in ("gifbuild", "giftext", "gif2rgb"):
        ctx.compile(name, [src / (name + ".c"), *objects], flags=flags)
        ctx.install(src / "doc" / (name + ".1"), f"usr/share/man/man1/{name}.1")
    ctx.license(src / "COPYING")
    notice = ctx.work / "notice.txt"
    notice.write_text(
        "giftext, gif2rgb  (C) Copyright 1989 Gershon Elber.\n"
        "gifbuild  (C) Copyright 1992 Eric Raymond.\n"
        "openbsd-reallocarray.c  Copyright (c) 2008 Otto Moerbeek <otto@drijf.net>\n"
    )
    ctx.license(notice)


if __name__ == "__main__":
    build_port(__file__, build)
