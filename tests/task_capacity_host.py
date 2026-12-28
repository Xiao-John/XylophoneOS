#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Exercise production process/thread allocation and reaping with simulated pages."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys
from kernel_process_wait_race_test import definition

ROOT = Path(__file__).resolve().parents[1]

def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--output', type=Path, default=ROOT / 'build/task_capacity_host')
    parser.add_argument('--sanitize', action='store_true')
    args = parser.parse_args()
    output = args.output.resolve(); output.mkdir(parents=True, exist_ok=True)
    for name in ('resource_capacity.h', 'resource_limits.h'):
        if (ROOT / 'src/shared/include/xos' / name).read_bytes() != (ROOT / 'src/ports/glibc/sysdeps/xos/xos' / name).read_bytes():
            raise ValueError('glibc/shared capacity headers differ: ' + name)
    source = (ROOT / 'src/kernel/runtime/tasks.cpp').read_text()
    records = source[source.index('constexpr u64 user_base'):source.index('enum class ipc_v1_call_state')]
    # Context capture is part of dispatch, outside the allocation/reaping path.
    records = records.replace('bool domain_capture_scheduled(struct thread_record&, interrupt_frame&);', '')
    for signature in ('struct fork_copy_transaction', 'struct vm2_failure_injection', 'struct vm2_page_transaction'):
        records += definition(source, signature).rstrip() + ';\n'
    (output / 'capacity_records.inc').write_text(records)
    signatures = (
        'thread_record& main_thread(process_record* process)',
        'i64 replacement_caller_error() {',
        'u64 page_align_up(u64 address)',
        'void copy_name(char (&destination)[12], const char* source)',
        'void append_text(char* buffer, u32& used, u32 capacity, const char* text)',
        'void append_decimal(char* buffer, u32& used, u32 capacity, u64 value)',
        'char state_label(const process_record& task)',
        'u32 tasklist_line(char (&buffer)[128], const process_record& task)',
        'bool primary_thread_record(const thread_record& thread, const process_record* except = nullptr)',
        'thread_record* free_thread(process_record* owner)',
        'process_record* free_slot()', 'completion_record* free_completion()',
        'bool map_user(u64 cr3, u64 virtual_address, u64 physical, page_permissions permissions)',
        'vma::map& process_areas(process_record* process)',
        'bool initialize_process_areas(process_record* process)',
        'vma::kind image_page_kind(u64 address)',
        'bool claim_area_page(process_record* process, u64 address, vma::kind type, u64 owner,',
        'void restore_area_page(process_record* process, u64 address, const vma::area& previous)',
        'void decommit_area_page(process_record* process, u64 address)',
        'void release_thread_areas(thread_record& thread)',
        'bool reserve_thread_areas(thread_record& thread)',
        'process_record* prepare_task(const char* name)',
        'process_record* task_by_pid(u64 pid) {',
        'bool add_user_page(process_record* task, u64 address, const u8* bytes, u32 size,',
        'u32 task_index(process_record* task) {', 'void mark_reap(process_record* task) {',
        'bool fork_child_staged(const process_record* task)',
        'void destroy_task(process_record* task) {', 'void reap_dead() {',
        'void release_process_metadata(process_record* task) {', 'void collect_vm_metadata() {',
        'bool valid_header(const thread_header& header, u32 size)',
        'template<class T> i64 read_thread_request(u64 address, T& request)',
        'thread_record* thread_by_id(u64 tid)',
        'bool release_thread_range(thread_record& thread, u64 begin, u64 end)',
        'void reap_threads() {',
    )
    implementation = ''.join(definition(source, signature) for signature in signatures)
    implementation += '''
i64 capacity_syscall(u64 number, u64 first, u64 second = 0, u64 third = 0) {
    interrupt_frame storage{};
    storage.first = first; storage.second = second; storage.third = third;
    auto* frame = &storage;
    i64 result = process_error_invalid;
    switch (number) {
'''
    implementation += ''.join(definition(source, signature) for signature in (
        'case sys_thread_profile: {', 'case sys_thread_prepare: {', 'case sys_thread_abort: {',
        'case sys_tasklist: {', 'case sys_process_stats: {'))
    implementation += '} return result; }\n'
    (output / 'capacity_implementation.inc').write_text(implementation)
    command = [os.environ.get('CXX', 'c++'), '-std=c++20', '-O1', '-g', '-Wall', '-Wextra', '-Werror',
               '-DXOS_COW1_PROBE=0', '-DXOS_VM1_PROBE=0', '-DXOS_PC_RUNTIME=1', '-DXOS_FOREIGN_DOMAIN=1',
               '-I', str(output), '-I', str(ROOT / 'src/kernel'),
               '-I', str(ROOT / 'src/kernel/include'), '-I', str(ROOT / 'src/shared/include'),
               str(ROOT / 'tests/task_capacity_host.cpp'), '-o', str(output / 'test')]
    environment = os.environ.copy()
    if args.sanitize:
        command[1:1] = ['-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-fno-omit-frame-pointer']
        environment['ASAN_OPTIONS'] = 'detect_leaks=0:abort_on_error=1'
        environment['UBSAN_OPTIONS'] = 'halt_on_error=1:print_stacktrace=1'
    paths = [ROOT / 'src/kernel/runtime/tasks.cpp', Path(__file__).resolve(), ROOT / 'tests/task_capacity_host.cpp',
             ROOT / 'tests/resource_limits_sdk_host.cpp', ROOT / 'src/user/include/xos/sdk.hpp',
             ROOT / 'src/ports/glibc/sysdeps/xos/xos/resource.h', ROOT / 'src/ports/glibc/sysdeps/xos/xos/resource_limits.h']
    for folder in ('src/kernel/core', 'src/kernel/include', 'src/shared/include'):
        paths += [p for p in (ROOT / folder).rglob('*') if p.suffix in ('.h', '.hpp')]
    sources = {str(p.relative_to(ROOT)): hashlib.sha256(p.read_bytes()).hexdigest() for p in sorted(set(paths))}
    with (output / 'compile.log').open('w') as log:
        subprocess.run(command, stdout=log, stderr=subprocess.STDOUT, check=True)
        wrapper_command = [os.environ.get('CXX', 'c++'), '-std=c++20', '-Wall', '-Wextra', '-Werror',
                           '-I', str(ROOT / 'src/user/include'), '-I', str(ROOT / 'src/shared/include'),
                           str(ROOT / 'tests/resource_limits_sdk_host.cpp'), '-o', str(output / 'sdk_test')]
        subprocess.run(wrapper_command, stdout=log, stderr=subprocess.STDOUT, check=True)
        subprocess.run([str(output / 'sdk_test')], stdout=log, stderr=subprocess.STDOUT, check=True)
        public_header = output / 'resource_header.c'
        public_header.write_text('#include <xos/resource.h>\nlong check(struct xos_resource_limits *p) { return xos_query_resource_limits(p); }\n')
        # The glibc header under test embeds the PC syscall convention.
        target = ['-arch', 'x86_64'] if sys.platform == 'darwin' else []
        subprocess.run([os.environ.get('CC', 'cc'), *target, '-std=c11', '-Wall', '-Wextra', '-Werror',
                        '-I', str(ROOT / 'src/ports/glibc/sysdeps/xos'), '-c', str(public_header),
                        '-o', str(output / 'resource_header.o')], stdout=log, stderr=subprocess.STDOUT, check=True)
    run = subprocess.run([str(output / 'test')], capture_output=True, text=True, env=environment, timeout=120)
    (output / 'host.log').write_text(run.stdout + run.stderr)
    print(run.stdout + run.stderr, end='')
    report = {'status': 'passed' if run.returncode == 0 else 'failed', 'guest': 'not_run',
              'scope': 'production object_table, prepare_task, destroy/reap, VMA ownership and sys9/sys52/sys38/sys40; simulated page allocator and privilege boundary',
              'sources': sources, 'command': command, 'sdk_wrapper_command': wrapper_command,
              'sdk_wrapper_and_c_header': 'passed', 'sanitizers': ['address', 'undefined'] if args.sanitize else [],
              'leak_sanitizer': 'not_run_ptrace_environment; allocator ownership ledger asserted empty',
              'results': [line for line in run.stdout.splitlines() if line.startswith('PASS ')]}
    (output / 'report.json').write_text(json.dumps(report, indent=2) + '\n')
    if run.returncode: raise SystemExit(run.returncode)

if __name__ == '__main__': main()
