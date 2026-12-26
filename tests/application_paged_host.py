#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Check production COW data pages, reclaim, legacy export and persistence cuts."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import shlex
import subprocess

ROOT = Path(__file__).resolve().parents[1]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    args.output.mkdir(parents=True, exist_ok=True)
    sources = ['tests/fixtures/application_paged_host.cpp', 'src/user/storage/application_volume.cpp',
               'src/user/storage/application_files.cpp']
    inputs = sources + ['src/user/storage/application_volume.hpp', 'src/user/storage/application_files.hpp',
                        'src/user/include/xos/fault_sha256.hpp', 'tests/application_paged_host.py']

    def snapshot():
        return {path: hashlib.sha256((ROOT / path).read_bytes()).hexdigest() for path in inputs}

    report = {'status': 'failed', 'guest': 'not_run', 'sources': snapshot()}
    binary = args.output / 'application_paged_host'
    try:
        subprocess.run([*shlex.split(os.environ.get('CXX', 'c++')), '-std=c++20', '-O2',
                        '-Wall', '-Wextra', '-Werror', '-Wconversion', '-I', str(ROOT / 'src/user'),
                        '-I', str(ROOT / 'src/shared/include'), '-idirafter', str(ROOT / 'src/user/include'),
                        *(str(ROOT / source) for source in sources), '-o', str(binary)], check=True)
        run = subprocess.run([str(binary)], capture_output=True, text=True, timeout=60)
        report.update(stdout=run.stdout, stderr=run.stderr)
        print(run.stdout, end='')
        if run.returncode:
            raise RuntimeError(run.stderr or f'fixture exited {run.returncode}')
        if report['sources'] != snapshot():
            raise RuntimeError('source changed during direct check')
        report['status'] = 'passed'
    finally:
        (args.output / 'report.json').write_text(json.dumps(report, indent=2) + '\n')


if __name__ == '__main__':
    main()
