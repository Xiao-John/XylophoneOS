#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Portable checks for the paired Apple firmware parser and EL0 queue handling."""

import os
from pathlib import Path
import platform
import subprocess
import tempfile

root = Path(__file__).resolve().parents[1]


def main():
    with tempfile.TemporaryDirectory(prefix="xew_host_") as folder:
        for name in ("firmware", "console", "protocol"):
            binary = Path(folder) / name
            subprocess.run([os.environ.get("CXX", "c++"), "-std=c++20", "-O2", "-Wall", "-Wextra",
                            "-Werror", "-fsanitize=address,undefined", "-fno-omit-frame-pointer",
                            "-Isrc/kernel/include", "-Isrc/kernel", "-Isrc/shared/include",
                            "-Isrc/boot/uefi", "-Isrc/user/include", "-Isrc/user/services", "-Isrc/user/drivers",
                            f"tests/fixtures/xew/{name}.cpp",
                            "-o", binary], cwd=root, check=True)
            subprocess.run([binary], check=True, timeout=20)
        if platform.system() == "Darwin":
            source = root / "tools/xew_macos/Sources/xew"
            binary = Path(folder) / "agent_frames"
            subprocess.run(["swiftc", "-swift-version", "6", "-parse-as-library",
                            source / "cli.swift", source / "agent_protocol.swift",
                            root / "tests/fixtures/xew/agent_frames.swift", "-o", binary],
                           cwd=root, check=True, timeout=90)
            subprocess.run([binary, folder], check=True, timeout=20)


if __name__ == "__main__":
    main()
