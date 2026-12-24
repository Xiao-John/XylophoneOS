#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Build four file comparison and digest tools from the sbase release."""
import hashlib
from pathlib import Path
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "_local"))
from local_port import build_port


def build(ctx):
    src = ctx.source
    lib = src / "libutil"
    flags = ["-std=c99", "-D_FILE_OFFSET_BITS=64"]
    common = ctx.objects([lib / "eprintf.c", lib / "fshut.c"], flags=flags)
    digest = ctx.objects([lib / "crypt.c"], flags=flags)
    commands = {
        "cmp": [],
        "comm": [lib / "linecmp.c"],
        "sha256sum": [*digest, lib / "sha256.c"],
        "sha512sum": [*digest, lib / "sha512.c"],
    }
    for name, extra in commands.items():
        ctx.compile(name, [src / (name + ".c"), *common, *extra], flags=flags)
        ctx.install(src / (name + ".1"), f"usr/share/man/man1/{name}.1")

    # Generate independent reference lists with the exact installed paths.
    share = "usr/share/sbase_check"
    samples = ("left.txt", "right.txt")
    for name in samples:
        ctx.install(ctx.here / name, f"{share}/{name}")
    for algorithm in ("sha256", "sha512"):
        path = ctx.work / (algorithm + ".txt")
        with path.open("w", encoding="ascii", newline="\n") as checksums:
            for name in samples:
                value = hashlib.new(algorithm, (ctx.here / name).read_bytes()).hexdigest()
                checksums.write(f"{value}  /{share}/{name}\n")
        ctx.install(path, f"{share}/{path.name}")

    ctx.license(src / "LICENSE")
    notices = ctx.work / "notices.txt"
    with notices.open("wb") as output:
        for path in [src / "arg.h", src / "sha256.h", lib / "sha256.c",
                     src / "sha512.h", lib / "sha512.c"]:
            header = path.read_bytes().split(b"*/", 1)[0] + b"*/"
            output.write(path.relative_to(src).as_posix().encode() + b"\n" + header + b"\n\n")
    ctx.license(notices)


if __name__ == "__main__":
    build_port(__file__, build)
