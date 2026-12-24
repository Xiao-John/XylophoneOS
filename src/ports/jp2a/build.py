#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Build the JPEG-only jp2a terminal converter with the shared IJG source."""
from pathlib import Path
import shutil
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "_local"))
from local_port import build_port, load_json, require, required_path, sha_file, unpack


def jpeg_decoder(ctx):
    path = ctx.here.parent / "jpeg/source_lock.json"
    require(sha_file(path) == ctx.lock["jpeg_lock_sha256"], "IJG source lock changed")
    lock = load_json(path)
    require(lock["archive"] == ctx.lock["jpeg_archive"] and
            lock["sha256"] == ctx.lock["jpeg_sha256"], "IJG source mismatch")
    work = ctx.work / "jpeg"
    work.mkdir()
    jpeg = unpack(required_path("XOS_JPEG_ARCHIVE"), lock, work)
    require(sha_file(jpeg / "README") == lock["license_sha256"], "IJG license mismatch")
    ctx.receipt["jpeg_input"] = {k: lock[k] for k in ("version", "archive", "url", "sha256")}
    ctx.license(jpeg / "README", "jpeg/README")
    shutil.copyfile(jpeg / "jconfig.txt", jpeg / "jconfig.h")
    # IJG makefile.ansi common and decompression units, using the heap manager.
    units = """
        jaricom jcomapi jutils jerror jmemmgr jmemnobs
        jdapimin jdapistd jdarith jdtrans jdatasrc jdmaster jdinput jdmarker
        jdhuff jdmainct jdcoefct jdpostct jddctmgr jidctfst jidctflt jidctint
        jdsample jdcolor jquant1 jquant2 jdmerge
    """
    objects = ctx.objects([jpeg / (unit + ".c") for unit in units.split()], flags=["-std=c99"])
    return jpeg, objects


def build(ctx):
    src = ctx.source
    require(sha_file(src / "COPYING") == ctx.lock["license_sha256"], "jp2a license mismatch")
    jpeg, objects = jpeg_decoder(ctx)
    # src/Makefile.am plus configure.ac header and package definitions.
    # Leave the optional FEAT_CURL and FEAT_TERMLIB macros undefined.
    units = "aspect_ratio html terminal curl jp2a options image".split()
    flags = [
        "-std=c99", "-I", str(src / "include"), "-I", str(jpeg),
        "-DHAVE_UNISTD_H=1", "-DHAVE_STDLIB_H=1", "-DHAVE_STRING_H=1",
        "-DHAVE_MEMSET=1", f'-DPACKAGE_STRING="jp2a {ctx.lock["version"]}"',
        '-DPACKAGE_BUGREPORT="chris-r@posteo.net"',
    ]
    sources = [src / "src" / (unit + ".c") for unit in units]
    ctx.compile("jp2a", [*sources, *objects], flags=flags)
    ctx.license(src / "COPYING")
    notice = ctx.work / "notice.txt"
    notice.write_text(
        "jp2a\nCopyright 2006-2016 Christian Stigen Larsen\n"
        "Copyright 2020 Christoph Raitzig\nGNU General Public License v2.\n\n"
        "This software is based in part on the work of the Independent JPEG Group.\n"
    )
    ctx.license(notice)
    ctx.install(src / "man/jp2a.1", "usr/share/man/man1/jp2a.1")


if __name__ == "__main__":
    build_port(__file__, build)
