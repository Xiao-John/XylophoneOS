#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Portable checks for the paired Apple firmware parser and EL0 queue handling."""

import os
from pathlib import Path
import subprocess
import tempfile

root = Path(__file__).resolve().parents[1]


def main():
    with tempfile.TemporaryDirectory(prefix="xew_host_") as folder:
        for name in ("firmware", "console"):
            binary = Path(folder) / name
            subprocess.run([os.environ.get("CXX", "c++"), "-std=c++20", "-O2", "-Wall", "-Wextra",
                            "-Werror", "-fsanitize=address,undefined", "-fno-omit-frame-pointer",
                            "-Isrc/kernel/include", "-Isrc/kernel", "-Isrc/shared/include",
                            "-Isrc/boot/uefi", "-Isrc/user/drivers", f"tests/fixtures/xew/{name}.cpp",
                            "-o", binary], cwd=root, check=True)
            subprocess.run([binary], check=True, timeout=20)


if __name__ == "__main__":
    main()
