#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Build FIGlet and its three bundled FLF fonts from a local source archive."""
from pathlib import Path
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "_local"))
from local_port import build_port


def build(ctx):
    src = ctx.source
    # Upstream's optional TLF reader requires arpa/inet.h. FLF is self-contained.
    ctx.compile("figlet", ["figlet.c", "zipio.c", "crc.c", "inflate.c"],
                flags=["-std=gnu11", "-include", "unistd.h",
                       '-DDEFAULTFONTDIR="/usr/share/figlet"', '-DDEFAULTFONTFILE="standard"'])
    for name in ("standard.flf", "slant.flf", "digital.flf"):
        ctx.install(src / "fonts" / name, "usr/share/figlet/" + name)

    ctx.license(src / "LICENSE")
    # Preserve the explicit font grant and the separate zip reader notices.
    notices = ctx.work / "notices.txt"
    with notices.open("wb") as out:
        for name, blocks in (("figlet.c", 1), ("zipio.c", 3), ("crc.c", 3), ("inflate.c", 4)):
            # Upstream records the zip reader permissions and history in distinct comments.
            comments = (src / name).read_bytes().split(b"*/", blocks)
            out.write(name.encode() + b"\n" + b"*/".join(comments[:blocks]) + b"*/\n\n")
    ctx.license(notices)


if __name__ == "__main__":
    build_port(__file__, build)
