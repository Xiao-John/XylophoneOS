#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Exercise the ClarkE page-process entry point with host pthreads."""

import argparse
import os
from pathlib import Path
import subprocess
import tempfile


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--sanitize', action='store_true')
    args = parser.parse_args()
    flags = ['-O1', '-fsanitize=address,undefined', '-fno-sanitize-recover=all',
             '-fno-omit-frame-pointer'] if args.sanitize else ['-O2']
    fixtures = Path(__file__).resolve().parent / 'fixtures/webkit'
    with tempfile.TemporaryDirectory(prefix='clarke_page_owner_') as work:
        binary = Path(work) / 'owner'
        for fixture, expected in (('page_owner_smoke.cpp', 0), ('page_owner_failure_host.cpp', 13)):
            subprocess.run([os.environ.get('CXX', 'c++'), '-std=c++20', '-pthread', *flags,
                            '-fno-exceptions', '-fno-rtti', '-Wall', '-Wextra', '-Werror',
                            fixtures / fixture, '-o', binary], check=True, timeout=60)
            result = subprocess.run([binary], capture_output=True, text=True, timeout=10)
            if result.returncode != expected:
                raise RuntimeError(f'{fixture} exited {result.returncode}: {result.stderr}')
            if expected == 0 and result.stdout.strip() != 'CLARKE_PAGE_OWNER_PASS stack=1048576 cleanups=4':
                raise RuntimeError(f'{fixture} unexpected output: {result.stdout!r}')
            print(f'PASS {fixture} exit={result.returncode}')


if __name__ == '__main__':
    main()
