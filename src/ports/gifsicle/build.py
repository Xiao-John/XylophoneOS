#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Build Gifsicle and Gifdiff without X11, shell commands or worker threads."""
from pathlib import Path
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "_local"))
from local_port import build_port, require, sha_file


def configure(root, version):
    """Complete the upstream config.h template for the fixed x86-64 profile."""
    names = """
        CBRTF INT64_T INTTYPES_H POW SNPRINTF STDINT_H STDIO_H STDLIB_H STRERROR
        STRINGS_H STRING_H SYS_SELECT_H SYS_STAT_H SYS_TYPES_H UINT64_T UINTPTR_T UNISTD_H
    """
    settings = {"HAVE_" + name: "1" for name in names.split()}
    settings.update({
        "VERSION": f'"{version} (XOS port)"',
        "RANDOM": "rand",
        "PATHNAME_SEPARATOR": "'/'",
        "SIZEOF_FLOAT": "__SIZEOF_FLOAT__",
        "SIZEOF_UNSIGNED_INT": "__SIZEOF_INT__",
        "SIZEOF_UNSIGNED_LONG": "__SIZEOF_LONG__",
        "SIZEOF_VOID_P": "__SIZEOF_POINTER__",
        "STDC_HEADERS": "1",
    })
    template = (root / "config.h.in").read_text()
    for key, value in settings.items():
        marker = f"#undef {key}\n"
        require(marker in template, "missing config setting: " + key)
        template = template.replace(marker, f"#define {key} {value}\n")
    (root / "config.h").write_text(template)


def build(ctx):
    root = ctx.source
    require(sha_file(root / "COPYING") == ctx.lock["license_sha256"], "Gifsicle license mismatch")
    require(sha_file(root / "README.md") == ctx.lock["readme_sha256"], "Gifsicle notices mismatch")
    configure(root, ctx.lock["version"])
    src = root / "src"
    flags = ["-std=gnu11", "-DHAVE_CONFIG_H=1", "-DGIFSICLE_NO_SHELL=1", "-I.", "-Iinclude"]
    shared = ctx.objects([src / name for name in ("clp.c", "fmalloc.c", "giffunc.c", "gifread.c")],
                         flags=flags)
    units = "gifunopt kcolor merge optimize quantize support xform gifwrite gifsicle"
    ctx.compile("gifsicle", [*shared, *(src / (unit + ".c") for unit in units.split())], flags=flags)
    ctx.compile("gifdiff", [*shared, src / "gifdiff.c"], flags=flags)
    ctx.license(root / "COPYING")
    ctx.license(root / "README.md")
    for name in ("gifsicle.1", "gifdiff.1"):
        ctx.install(root / name, "usr/share/man/man1/" + name)


if __name__ == "__main__":
    build_port(__file__, build)
