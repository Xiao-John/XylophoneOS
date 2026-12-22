#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Build the upstream duk command using its portable, non-linenoise configuration."""
from pathlib import Path
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "_local"))
from local_port import build_port


def build(ctx):
    sources = ["src/duktape.c", "examples/cmdline/duk_cmdline.c"]
    flags = ["-Os", "-std=c99", "-I./examples/cmdline", "-I./src"]
    for module, directory in (("PRINTALERT", "print-alert"), ("CONSOLE", "console"),
                              ("LOGGING", "logging"), ("MODULE", "module-duktape")):
        flags.extend([f"-DDUK_CMDLINE_{module}_SUPPORT", f"-I./extras/{directory}"])
        sources.append(f"extras/{directory}/duk_{directory.replace('-', '_')}.c")
    ctx.compile("duk", sources, flags=flags)
    ctx.license(ctx.source / "LICENSE.txt")
    ctx.license(ctx.source / "AUTHORS.rst")
    ctx.install(ctx.here / "samples/notes.js", "usr/share/duktape/notes.js")


if __name__ == "__main__":
    build_port(__file__, build)
