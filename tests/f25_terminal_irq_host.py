#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Run the actual terminal receive worker/UART/mixed wait at injected native IO boundaries."""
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
    out = args.output.resolve()
    out.mkdir(parents=True, exist_ok=True)
    sources = [ROOT / name for name in ('src/user/sdk/mixed_wait.cpp', 'src/user/drivers/uart_16550.cpp',
                                       'tests/fixtures/f25_terminal_irq_host.cpp')]
    inputs = sources + [ROOT / name for name in ('src/user/services/terminal.cpp',
        'src/user/drivers/uart_16550.hpp', 'tests/fixtures/f25_mixed_wait_host.cpp')]
    for directory in ('src/user/include/xos', 'src/shared/include/xos'):
        inputs += list((ROOT / directory).glob('*.hpp'))
    inputs.append(Path(__file__).resolve())
    hashes = {str(path.relative_to(ROOT)): hashlib.sha256(path.read_bytes()).hexdigest() for path in sorted(set(inputs))}
    binary = out / 'f25_terminal_irq_host'
    subprocess.run([*shlex.split(os.environ.get('CXX', 'c++')), '-std=c++20', '-O1', '-g',
        '-Wall', '-Wextra', '-Werror', '-Wconversion', '-Wshadow', '-DXOS_UART_TEST',
        '-ffunction-sections', '-fdata-sections', '-I', str(ROOT / 'src/shared/include'),
        '-idirafter', str(ROOT / 'src/user/include'), *map(str, sources), '-Wl,--gc-sections', '-o', str(binary)], check=True)
    run = subprocess.run([str(binary)], capture_output=True, text=True, timeout=20)
    report = {'status': 'passed' if not run.returncode else 'failed', 'guest': 'not_run',
              'scope': 'actual terminal receive worker, UART driver and SDK; kernel and port IO injected',
              'sources': hashes, 'stdout': run.stdout, 'stderr': run.stderr}
    (out / 'report.json').write_text(json.dumps(report, indent=2) + '\n')
    print(run.stdout, end='')
    if run.returncode:
        raise SystemExit(run.stderr or f'fixture exited {run.returncode}')


if __name__ == '__main__':
    main()
