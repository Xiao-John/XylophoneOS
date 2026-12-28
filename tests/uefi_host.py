#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Check shared UEFI memory map normalization and kernel ELF admission for both ISAs."""

from pathlib import Path
import subprocess
import tempfile

from uefi_boot_smoke import check_host_memory_map_normalizer

ROOT = Path(__file__).resolve().parents[1]


def main():
    with tempfile.TemporaryDirectory(prefix="xos_uefi_elf_") as directory:
        check_host_memory_map_normalizer(Path(directory))
        binary = Path(directory) / "elf_admission"
        subprocess.run([
            "c++", "-std=c++20", "-Wall", "-Wextra", "-Werror", "-O2",
            "-Isrc/kernel/include", "-Isrc/shared/include", "-Isrc/boot/uefi",
            "tests/fixtures/uefi/elf_admission.cpp", "-o", str(binary),
        ], cwd=ROOT, check=True)
        subprocess.run([str(binary)], check=True)


if __name__ == "__main__":
    main()
