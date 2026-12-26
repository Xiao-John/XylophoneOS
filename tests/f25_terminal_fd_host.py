#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Run actual terminal mixed-wait/FD/client code with injected native traps."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import shlex
import subprocess

ROOT = Path(__file__).resolve().parents[1]
PORT = ROOT / 'src/ports/glibc/sysdeps/xos'
CASES = ('mixed', 'io_barrier', 'handoff', 'aliases', 'contended', 'malformed', 'death', 'backpressure')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    out = args.output.resolve()
    out.mkdir(parents=True, exist_ok=True)
    c_sources = [PORT / f'{name}.c' for name in ('xos_file_runtime', 'xos_file_session', 'xos_net2_socket')]
    cpp_sources = [ROOT / name for name in (
        'src/user/sdk/mixed_wait.cpp', 'src/ports/glibc/mixed_wait_fd.cpp',
        'src/ports/glibc/terminal_support.cpp', 'src/user/sdk/terminal_client.cpp',
        'tests/fixtures/f25_terminal_fd_host.cpp')]
    inputs = c_sources + cpp_sources + [ROOT / 'tests/fixtures/f25_mixed_wait_host.cpp', Path(__file__).resolve()]
    inputs += list(PORT.glob('*.h'))
    for name in ('src/user/include/xos', 'src/shared/include/xos'):
        inputs += list((ROOT / name).glob('*.hpp'))

    def snapshot():
        return {str(path.relative_to(ROOT)): hashlib.sha256(path.read_bytes()).hexdigest()
                for path in sorted(set(inputs))}

    hashes = snapshot()
    report = {'status': 'failed', 'guest': 'not_run', 'sources': hashes, 'results': [],
              'scope': 'production mixed wait, terminal native client and glibc FD/session/bridge; native traps and peer injected'}
    (out / 'report.json').write_text(json.dumps(report, indent=2) + '\n')
    common = ['-O1', '-g', '-Wall', '-Wextra', '-Werror', '-Wconversion', '-Wshadow',
              '-ffunction-sections', '-fdata-sections', '-I', str(PORT)]
    objects = []
    for source in c_sources:
        obj = out / (source.stem + '.o')
        subprocess.run([*shlex.split(os.environ.get('CC', 'cc')), '-std=gnu11', '-DXOS_GLIBC_FILE_TEST',
                        *common, '-c', str(source), '-o', str(obj)], check=True)
        objects.append(obj)
    binary = out / 'f25_terminal_fd_host'
    subprocess.run([*shlex.split(os.environ.get('CXX', 'c++')), '-std=c++20', *common,
                    '-I', str(ROOT / 'src/shared/include'), '-idirafter', str(ROOT / 'src/user/include'),
                    *map(str, cpp_sources), *map(str, objects), '-Wl,--gc-sections', '-o', str(binary)], check=True)
    try:
        for case in CASES:
            run = subprocess.run([str(binary), case], capture_output=True, text=True, timeout=20)
            report['results'].append({'case': case, 'status': 'passed' if not run.returncode else 'failed',
                                      'stdout': run.stdout, 'stderr': run.stderr})
            print(run.stdout, end='')
            if run.returncode:
                raise RuntimeError(run.stderr or f'{case} exited {run.returncode}')
        if hashes != snapshot():
            raise RuntimeError('source inputs changed during verification')
        report['status'] = 'passed'
        report['source_snapshot_verified'] = True
    finally:
        (out / 'report.json').write_text(json.dumps(report, indent=2) + '\n')


if __name__ == '__main__':
    main()
