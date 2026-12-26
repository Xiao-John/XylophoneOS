#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Exercise the production pinned boot payload reader and its failure cleanup."""
import argparse
import os
from pathlib import Path
import subprocess

ROOT = Path(__file__).resolve().parents[1]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--out', type=Path, default=ROOT / 'build/boot_payload_source_host')
    parser.add_argument('--sanitize', action='store_true')
    args = parser.parse_args()
    args.out.mkdir(parents=True, exist_ok=True)
    output = args.out.resolve() / 'reader'
    command = [os.environ.get('CXX', 'c++'), '-std=c++20', '-O1', '-g',
               '-Wall', '-Wextra', '-Wconversion', '-Wshadow', '-Werror',
               '-iquote', str(ROOT), '-I', str(ROOT / 'src/shared/include'),
               '-I', str(ROOT / 'src/user/include')]
    if args.sanitize:
        command += ['-fsanitize=undefined', '-fno-sanitize-recover=all']
    command += [str(ROOT / 'tests/fixtures/boot_payload_source.cpp'), '-o', str(output)]
    subprocess.run(command, check=True, cwd=ROOT)
    subprocess.run([str(output)], check=True, cwd=ROOT)


if __name__ == '__main__':
    main()
