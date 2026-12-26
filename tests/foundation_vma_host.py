#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Production VMA lifecycle and real page-table continuation teardown fixtures."""
import argparse
import os
from pathlib import Path
import subprocess
from kernel_process_wait_race_test import definition
ROOT = Path(__file__).resolve().parents[1]

def main():
    parser=argparse.ArgumentParser()
    parser.add_argument('--out',type=Path,default=ROOT/'build/foundation_vma_host')
    parser.add_argument('--sanitize',action='store_true')
    parser.add_argument('--case', choices=('lifecycle', 'continuation_grant_teardown', 'anonymous_compatibility'))
    args=parser.parse_args();args.out.mkdir(parents=True,exist_ok=True)
    source=(ROOT/'src/kernel/arch/x86_64/tasks.cpp').read_text()
    functions=('vma::map& process_areas(', 'bool initialize_process_areas(', 'vma::kind image_page_kind(',
        'bool claim_area_page(', 'void restore_area_page(', 'void decommit_area_page(',
        'void release_thread_areas(', 'bool reserve_thread_areas(', 'bool reserve_device_vma(',
        'void release_device_vma(', 'bool add_user_page(', 'i64 set_heap_break(', 'bool release_thread_range(')
    (args.out/'vma_production.inc').write_text('\n'.join(definition(source,name) for name in functions))
    records=('ipc_v1_grant_record','ipc_v1_grant_handle_record','ipc_v1_grant_mapping_record')
    (args.out/'grant_vma_records.inc').write_text('\n'.join(definition(source,'struct '+name+' {')+';' for name in records))
    grant_functions=('ipc_v1_grant_handle_record* ipc_v1_grant_handle_for(',
        'i64 ipc_v1_grant_preflight(', 'i64 ipc_v1_grant_release_status(',
        'i64 ipc_v1_remove_grant_mappings(', 'i64 ipc_v1_remove_grant_mapping(',
        'i64 ipc_v1_destroy_grant(', 'i64 ipc_v1_release_grant(', 'void ipc_v1_retry_grant_cleanup() {')
    (args.out/'grant_vma_production.inc').write_text('\n'.join(definition(source,name) for name in grant_functions))
    paging=(ROOT/'src/kernel/arch/x86_64/paging.cpp').read_text()
    paging_functions=('u64* ensure_table(', 'bool valid_vm_location(', 'bool empty_table(', 'u64* vm_leaf(',
        'bool valid_protection(', 'u64 vm_entry(', 'void vm_prune_empty_page_tables_in(',
        'memory_result vm_scan_page_in(', 'memory_result vm_prepare_page_in(', 'memory_result vm_lookup_page_in(',
        'memory_result vm_install_page_in(', 'memory_result vm_protect_page_in(',
        'memory_result vm_detach_page_in(', 'memory_result vm_remove_page_in(')
    (args.out/'continuation_paging.inc').write_text('\n'.join(definition(paging,name) for name in paging_functions))
    finish='void finish_task(process_record* task, process_outcome outcome, i64 code,\n                  u64 vector, u64 address, u64 instruction) {'
    (args.out/'vm2_release_record.inc').write_text(definition(source,'struct vm2_release_transaction {')+';')
    (args.out/'continuation_lifetime.inc').write_text(
        definition(source,'struct vm2_page_transaction {')+';\n'+definition(source,'i64 vm2_pressure(')+
        definition(source,'vma::area demand_zero_area(')+
        definition(source,'vm_step vm2_page_step(')+
        definition(source,'memory_result vm2_release_scan(')+definition(source,'vm_step vm2_release_step(')+
        definition(source,'i64 ipc_v1_remove_grant_mappings(')+
        definition(source,'i64 ipc_v1_remove_grant_mapping(')+definition(source,finish))
    common=[os.environ.get('CXX','c++'),'-std=c++20','-O1','-g','-Wall','-Wextra','-Wconversion','-Wshadow','-Werror',
        '-iquote',str(ROOT),'-I',str(ROOT/'src/kernel/include'),'-I',str(ROOT/'src/shared/include'),'-I',str(args.out.resolve())]
    if args.sanitize: common+=['-fsanitize=address,undefined','-fno-sanitize-recover=all','-fno-omit-frame-pointer']
    for name,files in (
        ('lifecycle',['tests/fixtures/foundation_memory/vma_lifecycle.cpp','src/kernel/core/memory.cpp']),
        ('continuation_grant_teardown',['tests/fixtures/foundation_memory/continuation_grant_teardown.cpp',
                                        'src/kernel/core/memory.cpp']),
        ('anonymous_compatibility',['tests/fixtures/vm1/reservations_test.cpp'])):
        if args.case and name != args.case: continue
        output=args.out.resolve()/name
        subprocess.run(common+[str(ROOT/file) for file in files]+['-o',str(output)],check=True,cwd=ROOT)
        environment=os.environ.copy()
        if args.sanitize:
            # This executor runs under ptrace; LeakSanitizer cannot inspect
            # its process tree. ASan/UBSan remain enabled; counters above
            # explicitly verify ownership recovery.
            environment['ASAN_OPTIONS']=environment.get('ASAN_OPTIONS','')+':detect_leaks=0'
        subprocess.run([str(output)],check=True,cwd=ROOT,env=environment)

if __name__=='__main__':main()
