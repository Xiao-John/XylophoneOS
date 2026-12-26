# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Run the real allocator, page tables and copyout transaction without ring 0.

CR3 reads, TLB instructions and the RAM direct-map boundary are replaced.
The real allocator owns a fixed host mapping; all COW/fork/protection/
reference-count algorithms are compiled unchanged from the kernel sources.
This does not qualify interrupt entry, hardware TLBs, or a guest boot.
"""
import argparse
import os
from pathlib import Path
import subprocess
import tempfile

repo_root = Path(__file__).resolve().parents[1]


def replace_definition(source, signature, replacement):
    start = source.index(signature)
    opening = source.index("{", start)
    depth, end = 1, opening + 1
    while depth:
        depth += (source[end] == "{") - (source[end] == "}")
        end += 1
    return source[:start] + replacement + source[end:]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--output', type=Path)
    parser.add_argument('--sanitize', action='store_true')
    args = parser.parse_args()
    source = (repo_root / "src/kernel/arch/x86_64/paging.cpp").read_text()
    replacements = (
        ("u64 read_cr3() {", "u64 read_cr3() { return host_active_cr3; }"),
        ("void flush_tlb() {", "void flush_tlb() {}"),
        ("void invalidate(u64 virtual_address) {",
         "void invalidate(u64 virtual_address) { (void)virtual_address; ++host_invalidations; }"),
        ("void* physical_pointer(u64 physical) {",
         "void* physical_pointer(u64 physical) { return reinterpret_cast<void*>(physical); }"),
        ("u64 physical_address(const void* pointer) {",
         "u64 physical_address(const void* pointer) { return reinterpret_cast<u64>(pointer); }"),
    )
    for signature, replacement in replacements:
        source = replace_definition(source, signature, replacement)
    source = "#include <xos/types.hpp>\nextern xos::u64 host_active_cr3, host_invalidations;\n" + source
    source += '''
namespace xos {
tlb::result host_cow_cpu_add() { return tlb_spaces.add_cpu(1, 23); }
tlb::result host_cow_cpu_switch(u64 root) {
    return tlb_spaces.switch_space(1, 23, root, []() { return true; });
}
}
'''
    with tempfile.TemporaryDirectory(prefix="xos_cow_runtime_") as temporary:
        directory = args.output.resolve() if args.output else Path(temporary)
        directory.mkdir(parents=True, exist_ok=True)
        (directory / "paging_host.cpp").write_text(source)
        (directory / "build_info.hpp").write_text("#pragma once\n")
        binary = directory / "cow_runtime_host_test"
        subprocess.run([
            os.environ.get("CXX", "c++"), "-std=c++20", "-Wall", "-Wextra", "-Werror",
            *(['-O1', '-g', '-fsanitize=undefined', '-fno-sanitize-recover=all'] if args.sanitize else []),
            "-I", str(directory), "-I", str(repo_root / "src/kernel/arch/x86_64"),
            "-I", str(repo_root / "src/kernel"), "-I", str(repo_root / "src/kernel/include"),
            "-I", str(repo_root / "src/shared/include"),
            str(directory / "paging_host.cpp"), str(repo_root / "src/kernel/core/memory.cpp"),
            str(repo_root / "tests/cow_runtime_host_test.cpp"), "-o", str(binary),
        ], check=True)
        subprocess.run([str(binary)], check=True)


if __name__ == "__main__":
    main()
