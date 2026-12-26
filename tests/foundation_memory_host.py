#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Production firmware allocator and x86 direct-map host regression fixtures."""
import argparse
import os
from pathlib import Path
import subprocess

ROOT = Path(__file__).resolve().parents[1]

def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--out', type=Path, default=ROOT / 'build/foundation_memory_host')
    parser.add_argument('--sanitize', action='store_true')
    args = parser.parse_args()
    args.out.mkdir(parents=True, exist_ok=True)
    for name in ('physical_memory', 'direct_map'):
        output = args.out.resolve() / name
        command = [os.environ.get('CXX', 'c++'), '-std=c++20', '-O1', '-g',
                   '-Wall', '-Wextra', '-Wconversion', '-Wshadow', '-Werror',
                   '-iquote', str(ROOT), '-I', str(ROOT / 'src/kernel/include'),
                   '-I', str(ROOT / 'src/shared/include')]
        if args.sanitize:
            command += ['-fsanitize=undefined', '-fno-sanitize-recover=all']
        command += [str(ROOT / 'tests/fixtures/foundation_memory' / (name + '.cpp'))]
        if name == 'physical_memory':
            command += [str(ROOT / 'src/kernel/core/memory.cpp')]
        command += ['-o', str(output)]
        subprocess.run(command, check=True, cwd=ROOT)
        subprocess.run([str(output)], check=True, cwd=ROOT)

if __name__ == '__main__':
    main()
