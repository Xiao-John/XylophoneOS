#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Exercise real sys84 peer authentication and ancestor selection on the host."""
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
    parser.add_argument('--sanitize', action='store_true')
    args = parser.parse_args()
    out = args.output.resolve(); out.mkdir(parents=True, exist_ok=True)
    source = (ROOT / 'src/kernel/arch/x86_64/tasks.cpp').read_text()
    budget = (ROOT / 'src/kernel/arch/x86_64/process_budget_tasks.inc').read_text()
    records = '\n'.join(definition(source, name).rstrip() + ';' for name in (
        'enum class task_state : u32', 'struct endpoint_record', 'struct ipc_connection_record', 'struct ipc_name_record'))
    records += definition(budget, 'struct process_budget_domain').rstrip() + ';\n'
    (out / 'peer_budget_records.inc').write_text(records)
    signatures = ('u32 endpoint_attach(', 'endpoint_record* endpoint_for(', 'process_record* task_by_pid(u64 pid) {',
                  'void revoke_ipc_channel(', 'bool create_generic_channel(', 'i64 query_ipc_peer_budget(',
                  'void revoke_generic_ipc_process(')
    implementation = '\n'.join(definition(source, name) for name in signatures)
    implementation += '''
i64 dispatch(u64 first, u64 second, u64 third) {
    i64 result = process_error_invalid;
    switch (sys_ipc_endpoint) {
''' + definition(source, 'case sys_ipc_endpoint: {') + '''
    }
    return result;
}
'''
    (out / 'peer_budget_implementation.inc').write_text(implementation)
    binary = out / 'ipc_peer_budget_host'
    command = [os.environ.get('CXX', 'c++'), '-std=c++20', '-Wall', '-Wextra', '-Werror',
               '-I', str(out), '-I', str(ROOT / 'src/user/include'), '-I', str(ROOT / 'src/shared/include'),
               str(ROOT / 'tests/fixtures/ipc_peer_budget_host.cpp'), '-o', str(binary)]
    if args.sanitize:
        command[1:1] = ['-O1', '-g', '-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-fno-omit-frame-pointer']
    environment = os.environ.copy()
    if args.sanitize:
        environment['ASAN_OPTIONS'] = 'detect_leaks=0:abort_on_error=1'
        environment['UBSAN_OPTIONS'] = 'halt_on_error=1:print_stacktrace=1'
    inputs = ['src/kernel/arch/x86_64/tasks.cpp', 'src/kernel/arch/x86_64/process_budget_tasks.inc',
              'src/shared/include/xos/ipc_peer_budget_abi.hpp', 'src/shared/include/xos/process_abi.hpp',
              'src/user/include/xos/sdk.hpp', 'tests/fixtures/ipc_peer_budget_host.cpp',
              'tests/ipc_peer_budget_host.py', 'tests/kernel_process_wait_race_test.py']
    report = {'status': 'failed', 'guest': 'not_run', 'sanitizers': args.sanitize,
              'scope': 'production sys84 dispatch, endpoint lifecycle and peer-budget snapshot',
              'sources': {path: hashlib.sha256((ROOT / path).read_bytes()).hexdigest() for path in inputs}}
    try:
        subprocess.run(command, check=True)
        run = subprocess.run([str(binary)], env=environment, text=True, capture_output=True)
        report.update(output=run.stdout, stderr=run.stderr, returncode=run.returncode)
        print(run.stdout, end='')
        if run.returncode:
            raise RuntimeError(run.stderr or f'fixture exited {run.returncode}')
        report['status'] = 'passed'
    finally:
        (out / 'report.json').write_text(json.dumps(report, indent=2) + '\n')


if __name__ == '__main__':
    main()
