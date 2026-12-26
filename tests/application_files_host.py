# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Exercise production application-volume file objects and sparse persistence."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import subprocess

ROOT = Path(__file__).resolve().parents[1]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--sanitize', action='store_true')
    args = parser.parse_args()
    args.output.mkdir(parents=True, exist_ok=True)
    binary = args.output / 'application_files_host'
    sources = ['tests/fixtures/application_files_host.cpp',
               'src/user/storage/application_volume.cpp', 'src/user/storage/application_files.cpp']
    flags = ['-O1', '-g', '-fsanitize=address,undefined', '-fno-omit-frame-pointer',
             '-fno-sanitize-recover=all'] if args.sanitize else ['-O2']
    command = [os.environ.get('CXX', 'c++'), '-std=c++20', *flags, '-Wall', '-Wextra', '-Werror',
               '-I', str(ROOT / 'src/user'), '-I', str(ROOT / 'src/shared/include'),
               '-idirafter', str(ROOT / 'src/user/include'),
               *(str(ROOT / source) for source in sources), '-o', str(binary)]
    subprocess.run(command, check=True)
    environment = os.environ.copy()
    if args.sanitize:
        environment['ASAN_OPTIONS'] = environment.get('ASAN_OPTIONS', '') + ':detect_leaks=0'
    run = subprocess.run([str(binary)], capture_output=True, text=True, env=environment)
    sources += ['src/user/storage/application_volume.hpp', 'src/user/storage/application_files.hpp',
                'src/user/include/xos/fault_sha256.hpp', 'tests/application_files_host.py']
    report = {'status': 'passed' if run.returncode == 0 else 'failed',
              'sanitizers': args.sanitize, 'guest': 'not_run', 'output': run.stdout, 'stderr': run.stderr,
              'sources': {path: hashlib.sha256((ROOT / path).read_bytes()).hexdigest() for path in sources}}
    (args.output / 'report.json').write_text(json.dumps(report, indent=2) + '\n')
    print(run.stdout, end='')
    if run.returncode:
        raise SystemExit(run.stderr or f'fixture exited {run.returncode}')


if __name__ == '__main__':
    main()
