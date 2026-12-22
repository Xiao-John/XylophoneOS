#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Run production per-grant observation with real local/global grant lifecycles."""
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
    source = (ROOT / 'src/kernel/arch/x86_64/tasks.cpp').read_text()
    records = source[source.index('constexpr u64 user_base'):source.index('enum class ipc_v1_call_state')]
    records = records.replace('object_table<completion_record, completion_capacity> completions;',
                              'completion_record completions[16];')
    for unused in ('execution_bindings domains;\n', 'void domain_release(struct process_record*);\n',
                   'void domain_expire();\n'):
        records = records.replace(unused, '')
    for name in ('ipc_v1_grant_record', 'ipc_v1_grant_handle_record', 'ipc_v1_grant_mapping_record'):
        records += definition(source, 'struct ' + name + ' {').rstrip() + ';\n'
    (out / 'grant_reference_records.inc').write_text(records)
    signatures = ('process_record* task_by_pid(u64 pid) {', 'u32 task_index(process_record* task) {',
                  'bool pinned_range(process_record* process, u64 begin, u64 end) {',
                  'ipc_v1_grant_handle_record* ipc_v1_grant_handle_for(',
                  'i64 ipc_v1_grant_preflight(', 'i64 ipc_v1_grant_close_status(',
                  'i64 ipc_v1_grant_release_status(', 'void ipc_v1_remove_grant_mapping(',
                  'void ipc_v1_destroy_grant(', 'i64 ipc_v1_release_grant(',
                  'bool ipc_v1_header_valid(', 'i64 ipc_v1_query_grant_references(')
    implementation = '\n'.join(definition(source, signature) for signature in signatures)
    dispatcher = definition(source, 'void* ipc_v1_syscall(interrupt_frame* frame) {')
    prefix_end = dispatcher.index('    if (action == static_cast<u64>(ipc_v1_action::query_features)) {')
    implementation += dispatcher[:prefix_end]
    for action in ('grant_reference_snapshot', 'grant_close'):
        implementation += definition(dispatcher, 'if (action == static_cast<u64>(ipc_v1_action::' + action + ')')
    implementation += '\nframe->rax = static_cast<u64>(ipc_v1_error::unsupported); return frame;\n}\n'
    (out / 'grant_reference_implementation.inc').write_text(implementation)
    binary = out / 'grant_reference_host'
    command = [os.environ.get('CXX', 'c++'), '-std=c++20', '-O1', '-g', '-Wall', '-Wextra', '-Werror',
               '-Wconversion', '-Wshadow', '-fsanitize=address,undefined', '-fno-sanitize-recover=all',
               '-fno-omit-frame-pointer', '-DXOS_COW1_PROBE=0', '-DXOS_VM1_PROBE=0',
               '-I', str(out), '-I', str(ROOT / 'src/kernel'), '-I', str(ROOT / 'src/kernel/include'),
               '-I', str(ROOT / 'src/shared/include'), '-idirafter', str(ROOT / 'src/user/include'),
               str(ROOT / 'tests/fixtures/ipc_v1_grant/reference_host.cpp'), '-o', str(binary)]
    inputs = ['src/kernel/arch/x86_64/tasks.cpp', 'src/shared/include/xos/ipc_v1_abi.hpp',
              'src/user/include/xos/ipc_v1.hpp', 'tests/fixtures/ipc_v1_grant/reference_host.cpp',
              'tests/ipc_v1_grant_reference_host.py', 'tests/kernel_process_wait_race_test.py']
    report = {'status': 'failed', 'guest': 'not_run', 'sanitizers': ['address', 'undefined'],
              'scope': 'production query, syscall flags/dispatch, preflight, mapping removal, local release and global destroy; page-table/refcount seams',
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
