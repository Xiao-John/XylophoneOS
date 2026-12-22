#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Build the Befunge-93 reference interpreter with two local examples."""
from pathlib import Path
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "_local"))
from local_port import build_port


def build(ctx):
    ctx.compile("bef", [ctx.source / "src/bef.c"],
                flags=["-std=c99", "-D_POSIX_C_SOURCE=200809L", "-fwrapv"])
    ctx.license(ctx.source / "LICENSE")
    # Original exercises, covered by this file's Apache-2.0 license.
    for name, program in {
        "hello.bf": '>"!SOX"v\nv  ,,,,<\n>91+,@\n',
        "multiply.bf": "67*.91+,@\n",
    }.items():
        path = ctx.work / name
        path.write_bytes(program.encode("ascii"))
        ctx.install(path, "usr/share/befunge/" + name)


if __name__ == "__main__":
    build_port(__file__, build)
