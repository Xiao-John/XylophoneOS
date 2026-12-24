#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Build the upstream md2html CLI with its Markdown parser and HTML renderer."""
from pathlib import Path
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "_local"))
from local_port import build_port


def build(ctx):
    src = ctx.source
    major, minor, release = ctx.lock["version"].split(".")
    # Match the translation units and --version defines from upstream CMake.
    ctx.compile("md2html", [
        src / "src/md4c.c",
        src / "src/md4c-html.c",
        src / "src/entity.c",
        src / "md2html/cmdline.c",
        src / "md2html/md2html.c",
    ], flags=[
        "-std=c11", "-Isrc",
        f"-DMD_VERSION_MAJOR={major}",
        f"-DMD_VERSION_MINOR={minor}",
        f"-DMD_VERSION_RELEASE={release}",
    ])
    ctx.install(src / "md2html/md2html.1", "usr/share/man/man1/md2html.1")
    ctx.install(ctx.here / "demo.md", "usr/share/md4c/demo.md")
    ctx.license(src / "LICENSE.md")


if __name__ == "__main__":
    build_port(__file__, build)
