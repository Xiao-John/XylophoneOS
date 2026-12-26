#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Build PNGcheck against the pinned zlib sources shared with MiniZip."""
import os
from pathlib import Path
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "_local"))
from local_port import build_port, load_json, require, required_path, sha_file, unpack


def build(ctx):
    require(sha_file(ctx.source / "LICENSE") == ctx.lock["license_sha256"], "PNGcheck license mismatch")
    path = ctx.here.parent / "minizip/source_lock.json"
    require(sha_file(path) == ctx.lock["zlib_lock_sha256"], "MiniZip source lock changed")
    lock = load_json(path)
    require(lock["archive"] == ctx.lock["zlib_archive"] and
            lock["sha256"] == ctx.lock["zlib_sha256"], "zlib source mismatch")
    work = ctx.work / "zlib"
    work.mkdir()
    default = required_path("XOS_SOURCE_ARCHIVE").with_name(lock["archive"])
    archive = Path(os.environ.get("XOS_ZLIB_ARCHIVE", default)).resolve()
    zlib = unpack(archive, lock, work)
    ctx.receipt["input"]["commit"] = ctx.lock["commit"]
    ctx.receipt["zlib_input"] = {key: lock[key] for key in ("version", "archive", "url", "sha256", "commit")}

    # The shared zlib subset computes its CRC table on first use.
    flags = ["-std=gnu11", "-I", str(zlib)]
    units = "adler32 crc32 inffast inflate inftrees zutil".split()
    objects = ctx.objects([zlib / (unit + ".c") for unit in units],
                          flags=[*flags, "-DDYNAMIC_CRC_TABLE"])
    # PNGcheck's include guard for the isatty declaration expects a Unix compiler predefined macro.
    ctx.compile("pngcheck", [ctx.source / "pngcheck.c", *objects],
                flags=[*flags, "-include", "unistd.h"])
    ctx.license(ctx.source / "LICENSE")
    ctx.license(zlib / "LICENSE", "zlib/LICENSE")
    ctx.install(ctx.source / "pngcheck.1", "usr/share/man/man1/pngcheck.1")


if __name__ == "__main__":
    build_port(__file__, build)
