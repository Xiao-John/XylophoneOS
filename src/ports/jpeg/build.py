#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Build the IJG conversion and coefficient transformation tools offline."""
from pathlib import Path
import shutil
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "_local"))
from local_port import build_port


def install_notices(ctx):
    ctx.license(ctx.source / "README")
    notices = [b"This software is based in part on the work of the Independent JPEG Group."]
    # Copy the original PBMPLUS notices, including each contributor's attribution.
    for filename in ("rdppm.c", "rdcolmap.c", "rdgif.c", "wrgif.c"):
        data = (ctx.source / filename).read_bytes()
        marker = data.index(b"Permission to use, copy")
        start = data.rindex(b"/*", 0, marker)
        end = data.index(b"*/", marker) + 2
        notices.append(filename.encode() + b"\n" + data[start:end])
    notice = ctx.work / "notice.txt"
    notice.write_bytes(b"\n\n".join(notices) + b"\n")
    ctx.license(notice)


def build(ctx):
    src = ctx.source
    # IJG's ANSI configuration enables BMP, GIF, PPM/PGM and Targa.
    shutil.copyfile(src / "jconfig.txt", src / "jconfig.h")
    # Follow Makefile.am with the upstream heap-only memory manager.
    common = """
        jaricom jcapimin jcapistd jcarith jccoefct jccolor jcdctmgr jchuff
        jcinit jcmainct jcmarker jcmaster jcomapi jcparam jcprepct jcsample
        jctrans jdapimin jdapistd jdarith jdatadst jdatasrc jdcoefct jdcolor
        jddctmgr jdhuff jdinput jdmainct jdmarker jdmaster jdmerge jdpostct
        jdsample jdtrans jerror jfdctflt jfdctfst jfdctint jidctflt jidctfst
        jidctint jquant1 jquant2 jutils jmemmgr jmemnobs cdjpeg rdswitch
    """
    tools = {
        "cjpeg": "cjpeg rdppm rdgif rdtarga rdbmp",
        "djpeg": "djpeg wrppm wrgif wrtarga wrbmp rdcolmap",
        "jpegtran": "jpegtran transupp",
    }

    def sources(names):
        return [src / (name + ".c") for name in names.split()]

    flags = ["-std=c99"]
    objects = ctx.objects(sources(common), flags=flags)
    for name, units in tools.items():
        ctx.compile(name, [*sources(units), *objects], flags=flags)
    install_notices(ctx)
    ctx.install(src / "usage.txt", "usr/share/jpeg/usage.txt")


if __name__ == "__main__":
    build_port(__file__, build)
