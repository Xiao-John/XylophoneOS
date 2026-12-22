#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Build YAJL's streaming parser, generator and two command-line programs."""
from pathlib import Path
import shutil
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "_local"))
from local_port import build_port


def build(ctx):
    src = ctx.source / "src"
    inc = ctx.work / "include"
    shutil.copytree(src / "api", inc / "yajl")
    flags = ["-std=gnu11", "-Os", "-I" + str(inc)]
    units = ["yajl", "yajl_alloc", "yajl_buf", "yajl_encode", "yajl_lex", "yajl_parser"]
    parser = ctx.objects([src / (unit + ".c") for unit in units], flags=flags)
    ctx.compile("json_verify", [ctx.source / "verify/json_verify.c", *parser], flags=flags)
    ctx.compile("json_reformat", [ctx.source / "reformatter/json_reformat.c",
                                  src / "yajl_gen.c", *parser], flags=flags)
    ctx.install(ctx.here / "notes.json", "usr/share/yajl/notes.json")
    ctx.license(ctx.source / "COPYING")


if __name__ == "__main__":
    build_port(__file__, build)
