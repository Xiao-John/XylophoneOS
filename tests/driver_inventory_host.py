#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Exercise the PCI snapshot SDK and driver matching against scripted sys112 replies."""
import os
from pathlib import Path
import subprocess
import tempfile


def main():
    root = Path(__file__).resolve().parents[1]
    with tempfile.TemporaryDirectory(prefix='xos_driver_inventory_') as directory:
        binary = Path(directory) / 'driver_inventory_host'
        subprocess.run([
            os.environ.get('CXX', 'c++'), '-std=c++20', '-O1', '-g', '-Wall', '-Wextra',
            '-Werror', '-Wshadow', '-Wconversion', '-fsanitize=address,undefined',
            '-fno-omit-frame-pointer', '-fno-exceptions', '-fno-rtti',
            '-I', str(root / 'src/shared/include'), '-I', str(root / 'src/user/include'),
            '-I', str(root / 'src/user/programs'), str(root / 'tests/driver_inventory_host.cpp'),
            '-o', str(binary)], check=True, cwd=directory)
        subprocess.run([str(binary)], check=True, cwd=directory, timeout=15,
                       env=dict(os.environ, UBSAN_OPTIONS='halt_on_error=1'))


if __name__ == '__main__':
    main()
