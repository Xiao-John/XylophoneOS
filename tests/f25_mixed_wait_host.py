#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Exercise the production native mixed-wait SDK through modeled kernel traps."""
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
    parser.add_argument('--sanitize', action='store_true')
    args = parser.parse_args()
    out = args.output.resolve()
    out.mkdir(parents=True, exist_ok=True)
    sources = ['src/user/sdk/mixed_wait.cpp', 'tests/fixtures/f25_mixed_wait_host.cpp']
    inputs = sources + ['src/user/include/xos/mixed_wait.hpp', 'src/user/include/xos/ipc_v1.hpp',
                       'src/shared/include/xos/ipc_v1_abi.hpp', 'tests/f25_mixed_wait_host.py']
    hashes = {name: hashlib.sha256((ROOT / name).read_bytes()).hexdigest() for name in inputs}
    binary = out / 'f25_mixed_wait_host'
    flags = ['-std=c++20', '-O1', '-g', '-Wall', '-Wextra', '-Werror', '-Wconversion', '-Wshadow',
             '-I', str(ROOT / 'src/shared/include'), '-idirafter', str(ROOT / 'src/user/include')]
    if args.sanitize:
        flags += ['-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-fno-pie', '-no-pie']
    subprocess.run([*shlex.split(os.environ.get('CXX', 'c++')), *flags,
                    *(str(ROOT / name) for name in sources), '-o', str(binary)], check=True)
    env = dict(os.environ, ASAN_OPTIONS='detect_leaks=0') if args.sanitize else None
    run = subprocess.run([str(binary)], capture_output=True, text=True, env=env, timeout=20)
    report = {'status': 'passed' if not run.returncode else 'failed', 'sanitizers': args.sanitize,
              'guest': 'not_run', 'scope': 'production SDK with modeled native traps',
              'sources': hashes, 'stdout': run.stdout, 'stderr': run.stderr}
    (out / 'report.json').write_text(json.dumps(report, indent=2) + '\n')
    print(run.stdout, end='')
    if run.returncode:
        raise SystemExit(run.stderr or f'fixture exited {run.returncode}')


if __name__ == '__main__':
    main()
