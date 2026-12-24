#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Build TinyScheme standalone with its Scheme startup library."""
from pathlib import Path
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "_local"))
from local_port import build_port


def build(ctx):
    ctx.compile("tinyscheme", [ctx.source / "scheme.c"], flags=[
        "-std=gnu11", "-DSTANDALONE=1", "-DUSE_DL=0",
        '-DInitFile="/usr/share/tinyscheme/init.scm"',
    ])
    ctx.license(ctx.source / "COPYING")
    ctx.install(ctx.source / "init.scm", "usr/share/tinyscheme/init.scm")
    ctx.install(ctx.here / "factorial.scm", "usr/share/tinyscheme/factorial.scm")


if __name__ == "__main__":
    build_port(__file__, build)
