#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Exercise the production PCM mixer/session core with bounded host output."""
import os
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]

def main():
    with tempfile.TemporaryDirectory(prefix='xos_pcm_core_') as directory:
        binary = Path(directory) / 'pcm_core_host'
        subprocess.run([os.environ.get('CXX', 'g++'), '-std=c++20', '-O1', '-g',
                        '-Wall', '-Wextra', '-Werror', '-Wconversion', '-Wshadow',
                        '-fsanitize=address,undefined', '-fno-omit-frame-pointer',
                        '-I', str(ROOT / 'src/shared/include'),
                        str(ROOT / 'tests/fixtures/ipc_device/pcm_core_host.cpp'),
                        str(ROOT / 'src/user/audio/pcm_core.cpp'), '-o', str(binary)], check=True)
        subprocess.run([str(binary)], check=True,
                       env=dict(os.environ, ASAN_OPTIONS='detect_leaks=0:halt_on_error=1',
                                UBSAN_OPTIONS='halt_on_error=1'))

if __name__ == '__main__':
    main()
