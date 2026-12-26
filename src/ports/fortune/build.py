#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Build BSD fortune and strfile with a small original default collection."""
from pathlib import Path
from struct import pack
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "_local"))
from local_port import build_port


def index_cards(cards):
    """Encode the default strfile v1 layout without a host C compiler."""
    lengths = []
    offsets = [0]
    size = 0
    for line in cards.splitlines(keepends=True):
        if line == b"%\n":
            lengths.append(size - offsets[-1])
            offsets.append(size + len(line))
        size += len(line)
    lengths.append(size - offsets[-1])
    offsets.append(size)
    if not min(lengths) or not min(lengths) <= 160 < max(lengths):
        raise ValueError("expected a mixture of short and long fortunes with no empty entries")
    header = pack(">5I4s", 1, len(lengths), max(lengths), min(lengths), 0, b"%")
    return header + pack(f">{len(offsets)}Q", *offsets)


def build(ctx):
    src = ctx.source / "fortune"
    data = "/usr/share/fortune"
    header = (src / "fortune/pathnames.h.in").read_text()
    (src / "fortune/pathnames.h").write_text(header.replace("@fortune_dir@", data))
    flags = ["-std=gnu11", "-D_GNU_SOURCE", "-Dlint"]
    ctx.compile("fortune", [src / "fortune/fortune.c"],
                flags=flags + ["-DNO_SETGID", "-DHAVE_REGCOMP=1", "-I", src / "strfile"])
    ctx.compile("strfile", [src / "strfile/strfile.c"], flags=flags)
    cards = ctx.here / "fortune_cards.txt"
    index = ctx.work / "fortunes.dat"
    index.write_bytes(index_cards(cards.read_bytes()))
    ctx.install(cards, "usr/share/fortune/fortunes")
    ctx.install(index, "usr/share/fortune/fortunes.dat")

    manual = ctx.work / "fortune.6"
    manual.write_text((src / "fortune/fortune.6.in").read_text().replace("@fortune_dir@", data))
    ctx.install(manual, "usr/share/man/man6/fortune.6")
    ctx.install(src / "strfile/strfile.8", "usr/share/man/man8/strfile.8")
    notices = ctx.work / "notices.txt"
    with notices.open("wb") as stream:
        for name in ("fortune/fortune.c", "fortune/pathnames.h.in", "strfile/strfile.c", "strfile/strfile.h"):
            text = (src / name).read_bytes()
            end = text.index(b"*/", text.index(b"Copyright (c)")) + 2
            stream.write(name.encode() + b"\n" + text[:end] + b"\n\n")
    ctx.license(ctx.source / "COPYING")
    ctx.license(notices)


if __name__ == "__main__":
    build_port(__file__, build)
