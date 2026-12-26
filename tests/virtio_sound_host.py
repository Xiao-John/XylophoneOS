#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Run the production sound driver against a bounded device-side MMIO/DMA model."""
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
    output = args.output.resolve()
    output.mkdir(parents=True, exist_ok=True)
    sources = ['tests/fixtures/ipc_device/virtio_sound_host.cpp', 'src/user/drivers/virtio_sound.cpp']
    flags = ['-O1', '-g', '-fsanitize=address,undefined', '-fno-omit-frame-pointer'] if args.sanitize else ['-O2']
    binary = output / 'virtio_sound_host'
    subprocess.run([os.environ.get('CXX', 'c++'), '-std=c++20', *flags, '-Wall', '-Wextra', '-Werror',
                    '-I', str(ROOT / 'src/user'), '-I', str(ROOT / 'src/shared/include'),
                    *(str(ROOT / path) for path in sources), '-o', str(binary)], check=True)
    env = os.environ.copy()
    if args.sanitize:
        env['ASAN_OPTIONS'] = env.get('ASAN_OPTIONS', '') + ':detect_leaks=0:halt_on_error=1'
        env['UBSAN_OPTIONS'] = env.get('UBSAN_OPTIONS', '') + ':halt_on_error=1'
    run = subprocess.run([str(binary)], text=True, capture_output=True, env=env)
    if run.returncode:
        raise SystemExit(run.stdout + run.stderr or f'fixture exited {run.returncode}')
    sources += ['src/user/drivers/virtio_sound.hpp', 'src/shared/include/xos/device_abi.hpp', 'tests/virtio_sound_host.py']
    report = {'status': 'passed', 'sanitizers': args.sanitize, 'guest': 'not_run_by_this_runner',
              'output': run.stdout, 'stderr': run.stderr,
              'sources': {path: hashlib.sha256((ROOT / path).read_bytes()).hexdigest() for path in sources}}
    (output / 'report.json').write_text(json.dumps(report, indent=2) + '\n')
    print(run.stdout, end='')


if __name__ == '__main__':
    main()
