#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Run production pipe creation/release with the real paged object table.

The allocator, process records and copyout are host fixtures; these tests do
not constitute guest qualification. No kernel process or device is emulated.
"""
import argparse
import os
from pathlib import Path
import subprocess
import tempfile

from kernel_process_wait_race_test import definition

ROOT = Path(__file__).resolve().parents[1]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--sanitize', action='store_true')
    args = parser.parse_args()
    source = (ROOT / 'src/kernel/arch/x86_64/tasks.cpp').read_text()
    records = '\n'.join(definition(source, 'struct ' + name + ' {').rstrip() + ';'
                        for name in ('stdio_route', 'pipe_reference', 'pipe_object'))
    records += '\n' + definition(source, 'enum class task_state :').rstrip() + ';'
    implementations = '\n'.join(definition(source, signature) for signature in (
        'pipe_reference* pipe_reference_for(process_record* task, u64 token) {',
        'void pipe_retain(u32 pipe_index, bool writable) {',
        'void pipe_release(u32 pipe_index, bool writable) {',
        'void stdio_route_release(process_record* owner, stdio_route& route) {',
        'bool stdio_route_copy(process_record* owner, stdio_route& destination, const stdio_route& source) {',
    ))
    dispatch = definition(source, 'case sys_pipe_create: {')
    with tempfile.TemporaryDirectory(prefix='xos_pipe_objects_') as tmp:
        temp = Path(tmp)
        (temp / 'pipe_records.inc').write_text(records)
        (temp / 'pipe_implementation.inc').write_text(implementations)
        (temp / 'pipe_create.inc').write_text(dispatch)
        (temp / 'pipe_stdio.inc').write_text(definition(source, 'case sys_process_stdio: {'))
        command = [os.environ.get('CXX', 'c++'), '-std=c++20', '-O1', '-g', '-Wall', '-Wextra', '-Werror',
                   '-I', str(temp), '-I', str(ROOT / 'src/kernel'),
                   '-I', str(ROOT / 'src/kernel/include'), '-I', str(ROOT / 'src/shared/include'),
                   str(ROOT / 'tests/fixtures/f23_pipe_objects_host.cpp'), '-o', str(temp / 'test')]
        if args.sanitize:
            command[1:1] = ['-fsanitize=address,undefined', '-fno-sanitize-recover=all']
        subprocess.run(command, check=True)
        subprocess.run([str(temp / 'test')], check=True)


if __name__ == '__main__':
    main()
