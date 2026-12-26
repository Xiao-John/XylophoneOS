#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Host regression for xypm digest validation and decoding."""
import shutil
import subprocess
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]


def main():
    output = ROOT / "build/xypm_digest_cases"
    output.mkdir(parents=True, exist_ok=True)
    compiler = shutil.which("clang++") or shutil.which("c++")
    if not compiler:
        raise RuntimeError("a C++ compiler is required")
    source = ROOT / "tests/fixtures/xypm_digest/digest_cases.cpp"
    binary = output / "digest_cases"
    command = [compiler, "-std=c++17", "-O1", "-Wall", "-Wextra", "-Werror",
               "-I" + str(ROOT / "src/user/include"),
               "-I" + str(ROOT / "src/shared/include"), str(source), "-o", str(binary)]
    subprocess.run(command, check=True)
    subprocess.run([str(binary)], check=True)


if __name__ == "__main__":
    main()
