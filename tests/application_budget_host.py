#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Run the actual loader with application-budget and desktop callback composition."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import subprocess
from kernel_process_wait_race_test import definition

ROOT = Path(__file__).resolve().parents[1]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    out = args.output.resolve(); out.mkdir(parents=True, exist_ok=True)
    supervisor = (ROOT / 'src/user/programs/supervisor.cpp').read_text()
    prior = definition(supervisor, 'struct launch_prepare_ctx').rstrip() + ';\n'
    prior += definition(supervisor, 'xos::i64 launch_prepare_child(')
    (out / 'application_launch_prepare.inc').write_text(prior)
    control = (ROOT / 'src/user/include/xos/interactium_control.hpp').read_text()
    (out / 'application_desktop_prepare.inc').write_text(definition(control, 'struct desktop_launch').rstrip() + ';\n')
    # All three supervisor application sources must actually install the root:
    # file launches, built-in desktop images, and legacy exec/spawn images.
    if supervisor.count('root_budget.install(options);') != 3:
        raise ValueError('supervisor application entry lost its root budget hook')
    sources = ['tests/fixtures/application_budget_host.cpp', 'src/user/loader/load.cpp',
               'src/user/loader/elf.cpp', 'src/user/sdk/file_client.cpp', 'src/user/sdk/text.cpp',
               'src/user/arch/x86_64/tls.cpp']
    binary = out / 'application_budget_host'
    command = [os.environ.get('CXX', 'c++'), '-std=c++20', '-O1', '-g', '-Wall', '-Wextra', '-Werror',
               '-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-fno-omit-frame-pointer',
               '-I', str(out), '-I', str(ROOT / 'src/shared/include'), '-idirafter', str(ROOT / 'src/user/include'),
               *(str(ROOT / path) for path in sources), '-o', str(binary)]
    inputs = sources + ['src/user/programs/supervisor.cpp', 'src/user/include/xos/application_budget.hpp',
                        'src/user/include/xos/interactium_control.hpp', 'tests/application_budget_host.py']
    report = {'status': 'failed', 'guest': 'not_run', 'sanitizers': ['address', 'undefined'],
              'scope': 'actual loader with production application-root and prepare callbacks; syscall/RPC seams',
              'sources': {p: hashlib.sha256((ROOT / p).read_bytes()).hexdigest() for p in inputs}}
    try:
        subprocess.run(command, check=True)
        run = subprocess.run([str(binary)], capture_output=True, text=True,
                             env=dict(os.environ, ASAN_OPTIONS='detect_leaks=0:abort_on_error=1',
                                      UBSAN_OPTIONS='halt_on_error=1:print_stacktrace=1'))
        report.update(output=run.stdout, stderr=run.stderr, returncode=run.returncode)
        print(run.stdout, end='')
        if run.returncode: raise RuntimeError(run.stderr or f'fixture exited {run.returncode}')
        report['status'] = 'passed'
    finally:
        (out / 'report.json').write_text(json.dumps(report, indent=2) + '\n')


if __name__ == '__main__':
    main()
