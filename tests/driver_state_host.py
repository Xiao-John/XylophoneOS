#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Run the supervisor's lifecycle decisions in isolation from kernel and device I/O."""

import os
from pathlib import Path
import subprocess
import tempfile


def main():
    root = Path(__file__).resolve().parents[1]
    with tempfile.TemporaryDirectory(prefix="xos_driver_state_") as directory:
        binary = Path(directory) / "driver_state_host"
        subprocess.run([
            os.environ.get("CXX", "c++"), "-std=c++20", "-O1", "-g",
            "-Werror", "-Wall", "-Wextra", "-Wshadow", "-Wconversion",
            "-fsanitize=address,undefined", "-fno-omit-frame-pointer", "-fno-exceptions", "-fno-rtti",
            "-I", str(root / "src/shared/include"), "-I", str(root / "src/user/programs"),
            str(root / "tests/driver_state_host.cpp"), "-o", str(binary),
        ], cwd=directory, check=True)
        subprocess.run([str(binary)], cwd=directory, check=True,
                       env=dict(os.environ, UBSAN_OPTIONS="halt_on_error=1"))


if __name__ == "__main__":
    main()
