#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Build the upstream clzip CLI with its fast and standard encoders."""
from pathlib import Path
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "_local"))
from local_port import build_port, require, sha_file


def build(ctx):
    src = ctx.source
    require(sha_file(src / "COPYING") == ctx.lock["license_sha256"], "Clzip license mismatch")
    units = "carg_parser lzip_index list encoder_base encoder fast_encoder decoder main"
    version = ctx.lock["version"]
    ctx.compile("clzip", [src / (unit + ".c") for unit in units.split()],
                flags=["-std=c99", f'-DPROGVERSION="{version} (XOS port)"'])
    ctx.license(src / "COPYING")
    ctx.install(src / "doc/clzip.1", "usr/share/man/man1/clzip.1")


if __name__ == "__main__":
    build_port(__file__, build)
