# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Exercise production paging retirement and allocator; replace only ISA boundaries."""
import argparse
import os
from pathlib import Path
import subprocess
from cow_runtime_host_test import replace_definition

ROOT = Path(__file__).resolve().parents[1]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--sanitize', action='store_true')
    args = parser.parse_args()
    output = args.output.resolve()
    output.mkdir(parents=True, exist_ok=True)
    source = (ROOT / 'src/kernel/arch/x86_64/paging.cpp').read_text()
    for signature, replacement in (
        ('u64 read_cr3() {', 'u64 read_cr3() { return host_active_cr3; }'),
        ('void write_cr3(u64 space) {',
         'void write_cr3(u64 space) { host_active_cr3 = space; ++host_invalidations; }'),
        ('void flush_tlb() {', 'void flush_tlb() { ++host_invalidations; }'),
        ('void invalidate(u64 virtual_address) {',
         'void invalidate(u64 virtual_address) { (void)virtual_address; }'),
        ('u64* table(u64 entry) {',
         'u64* table(u64 entry) { return static_cast<u64*>(physical_pointer(entry & address_mask)); }'),
        ('void* physical_pointer(u64 physical) {',
         '''void* physical_pointer(u64 physical) {
    assert(physical >= host_physical_begin && physical < host_physical_begin + host_physical_bytes);
    return host_physical_memory + (physical - host_physical_begin);
}'''),
        ('u64 physical_address(const void* pointer) {',
         '''u64 physical_address(const void* pointer) {
    const u64 address = reinterpret_cast<u64>(pointer), base = reinterpret_cast<u64>(host_physical_memory);
    return address >= base && address < base + host_physical_bytes ?
        host_physical_begin + address - base : address;
}'''),
        ('u64 supported_physical_address_limit() {',
         'u64 supported_physical_address_limit() { return max_managed_phys; }'),
    ):
        source = replace_definition(source, signature, replacement)
    source = '''#include <xos/types.hpp>
#include <cassert>
extern xos::u64 host_active_cr3, host_invalidations, host_physical_begin, host_physical_bytes;
extern xos::u8* host_physical_memory;
''' + source
    source += '''
namespace xos {
tlb::result host_cpu_add(u32 cpu, u64 incarnation) { return tlb_spaces.add_cpu(cpu, incarnation); }
tlb::result host_cpu_switch(u32 cpu, u64 incarnation, u64 root, bool success) {
    return tlb_spaces.switch_space(cpu, incarnation, root, [success]() { return success; });
}
tlb::result host_retire(u64 root, u64 now, u64 deadline, tlb::snapshot& output) {
    return tlb_spaces.begin(root, now, deadline, output);
}
tlb::result host_ack(tlb::ticket ticket, u32 cpu, u64 incarnation) {
    return tlb_spaces.acknowledge(ticket, cpu, incarnation);
}
tlb::result host_offline(u32 cpu, u64 incarnation) { return tlb_spaces.offline(cpu, incarnation); }
}
'''
    (output / 'paging_host.cpp').write_text(source)
    (output / 'build_info.hpp').write_text('#pragma once\n')
    command = [os.environ.get('CXX', 'c++'), '-std=c++20', '-O1', '-g',
               '-Wall', '-Wextra', '-Werror']
    if args.sanitize:
        command += ['-fsanitize=undefined', '-fno-sanitize-recover=all']
    for directory in (output, ROOT / 'src/kernel/arch/x86_64', ROOT / 'src/kernel',
                      ROOT / 'src/kernel/include', ROOT / 'src/shared/include'):
        command += ['-I', str(directory)]
    command += [str(output / 'paging_host.cpp'), str(ROOT / 'src/kernel/core/memory.cpp'),
                str(ROOT / 'tests/tlb_rendezvous_host_test.cpp'), '-o', str(output / 'probe')]
    subprocess.run(command, check=True)
    run = subprocess.run([str(output / 'probe')], capture_output=True, text=True)
    (output / 'host.log').write_text(run.stdout + run.stderr)
    print(run.stdout + run.stderr, end='')
    raise SystemExit(run.returncode)


if __name__ == '__main__':
    main()
