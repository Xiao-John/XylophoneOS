#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Compile Qt's C and C++ flags against the public XOS glibc directory ABI."""

import argparse
import os
from pathlib import Path
import shlex
import subprocess
from tempfile import TemporaryDirectory

ROOT = Path(__file__).resolve().parents[1]
TOOLCHAIN = ROOT / "src/ports/qt6/glibc/glibc_toolchain.cmake"
DIRENT = ROOT / "src/ports/glibc/sysdeps/xos/bits/dirent.h"

SOURCE = r"""
#include <dirent.h>
#if !__has_include(<xos/interactium_client.hpp>) || !__has_include(<xos/interactium_abi.hpp>)
# error Missing XOS headers
#endif
#ifndef __cplusplus
# define static_assert _Static_assert
#endif
static_assert(sizeof(struct dirent) == 272, "XOS glibc dirent size");
static_assert(__builtin_offsetof(struct dirent, d_type) == 10, "XOS glibc d_type");
static_assert(__builtin_offsetof(struct dirent, d_name) == 12, "XOS glibc d_name");
static_assert(__builtin_offsetof(struct dirent64, d_name) == 12, "XOS glibc d_name (LFS)");
"""


def test_headers(temporary, sdk):
    if sdk is None:
        # Reuse the target's actual public layout on hosts without a built SDK.
        sdk = temporary / "test sysroot"
        include = sdk / "usr/include"
        (include / "bits").mkdir(parents=True)
        (include / "sys").mkdir()
        (include / "sys/types.h").write_text("typedef unsigned long ino_t;\n")
        (include / "bits/dirent.h").write_bytes(DIRENT.read_bytes())
        (include / "dirent.h").write_text(
            "#define _DIRENT_H 1\n#define __USE_LARGEFILE64 1\n"
            "typedef unsigned long __ino_t, __ino64_t;\n#include <bits/dirent.h>\n")
        compilers = (os.environ.get("CC", "cc"), os.environ.get("CXX", "c++"))
    else:
        sdk = (sdk / "sysroot").resolve(strict=True)
        compilers = ("x86_64-elf-gcc", "x86_64-elf-g++")

    # Ask CMake for the actual toolchain flags, including their quoted paths.
    script = temporary / "probe.cmake"
    script.write_text('include("${toolchain}")\n'
                      'file(WRITE "c.flags" "${CMAKE_C_FLAGS_INIT}")\n'
                      'file(WRITE "cxx.flags" "${CMAKE_CXX_FLAGS_INIT}")\n')
    subprocess.run(["cmake", f"-Dtoolchain={TOOLCHAIN}", f"-DXOS_SOURCE_ROOT={ROOT}",
                    f"-DXOS_GLIBC_SDK={sdk}", f"-DXOS_GLIBC_TOOLS={temporary}",
                    "-P", script], cwd=temporary, check=True)
    for name, language, compiler in zip(("c", "cxx"), ("c", "c++"), compilers):
        flags = shlex.split((temporary / f"{name}.flags").read_text())
        subprocess.run([*shlex.split(compiler), *flags, "-fsyntax-only", "-x", language, "-"],
                       cwd=temporary, input=SOURCE, text=True, check=True)
        print(f"PASS {language}: glibc dirent layout and XOS SDK headers")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--sdk-build", type=Path, help="use the full cross SDK instead of the public layout fixture")
    args = parser.parse_args()
    with TemporaryDirectory(prefix="xos qt headers ") as directory:
        test_headers(Path(directory), args.sdk_build)
