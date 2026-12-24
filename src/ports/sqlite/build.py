#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Build SQLite's shell with the existing single-process portable XOS VFS."""
from pathlib import Path
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "_local"))
from local_port import build_port, require, sha_file


def build(ctx):
    support = ctx.here.parent / "cpython/sqlite"
    vfs = support / "xos_vfs.c"
    notice = support / "UPSTREAM_LICENSE.md"
    require(sha_file(vfs) == ctx.lock["vfs_sha256"], "SQLite VFS changed")
    require(sha_file(notice) == ctx.lock["license_sha256"], "SQLite license changed")
    ctx.features.add("directories")
    ctx.compile("sqlite3", ["shell.c", "sqlite3.c", vfs], flags=[
        "-Os", "-std=gnu11", "-I.", "-DSQLITE_OS_OTHER=1", "-DSQLITE_THREADSAFE=0",
        "-DSQLITE_OMIT_LOAD_EXTENSION=1", "-DSQLITE_OMIT_WAL=1", "-DSQLITE_TEMP_STORE=3",
        "-DSQLITE_DQS=0", "-DSQLITE_OMIT_POPEN=1", "-DSQLITE_NOHAVE_SYSTEM=1",
        "-DSQLITE_SHELL_NO_PASSWD=1", "-DSQLITE_NO_COLOR=1",
    ])
    ctx.license(notice, "blessing.txt")
    ctx.install(ctx.source / "sqlite3.1", "usr/share/sqlite/sqlite3.1")
    ctx.install(ctx.here / "notes.sql", "usr/share/sqlite/notes.sql")


if __name__ == "__main__":
    build_port(__file__, build)
