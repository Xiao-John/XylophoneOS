#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Exercise production pager pressure classification and unchanged reply semantics."""
import argparse
import os
from pathlib import Path
import subprocess
import tempfile

from kernel_process_wait_race_test import definition

ROOT = Path(__file__).resolve().parents[1]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--source', type=Path,
                        default=ROOT / 'src/kernel/arch/x86_64/tasks.cpp')
    parser.add_argument('--sanitize', action='store_true')
    args = parser.parse_args()
    source = args.source.read_text()
    types = (
        'enum class task_state :', 'struct stdio_route {', 'struct pipe_reference {',
        'struct ipc_v1_delegation_permission {', 'struct vm2_release_transaction {',
        'struct process_record {', 'struct thread_record :', 'enum class ipc_v1_call_state :',
        'struct ipc_v1_endpoint_record {', 'struct ipc_v1_call_record {',
    )
    records = '\n'.join(definition(source, name).rstrip() + ';' for name in types)
    signatures = ['void copy_bytes(void* destination, const void* source, u64 length) {']
    if 'i64 pager_pressure(' in source:
        signatures.append('i64 pager_pressure(')
    implementation = '\n'.join(definition(source, name) for name in signatures)
    implementation += definition(source, 'enum class pager_reply_kind {').rstrip() + ';\n'
    implementation += definition(source, 'i64 pager_complete_fault(')
    with tempfile.TemporaryDirectory(prefix='xos_pager_pressure_') as temporary:
        build = Path(temporary)
        (build / 'pager_records.inc').write_text(records)
        (build / 'pager_pressure.inc').write_text(implementation)
        binary = build / 'pager_pressure_host'
        command = [os.environ.get('CXX', 'c++'), '-std=c++20', '-O1', '-g',
                   '-Wall', '-Wextra', '-Wconversion', '-Wshadow', '-Werror',
                   '-DXOS_COW1_PROBE=0', '-DXOS_VM1_PROBE=0',
                   '-I', str(build), '-I', str(ROOT / 'src/kernel'),
                   '-I', str(ROOT / 'src/kernel/include'), '-I', str(ROOT / 'src/shared/include'),
                   str(ROOT / 'tests/fixtures/file_pager/pressure_host.cpp'), '-o', str(binary)]
        if args.sanitize:
            command[1:1] = ['-fsanitize=address,undefined', '-fno-sanitize-recover=all']
        subprocess.run(command, check=True)
        subprocess.run([str(binary)], check=True)


if __name__ == '__main__':
    main()
