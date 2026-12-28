# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Run real grant close preflight and fork admission against real reservations.

Definitions and records are extracted unchanged from tasks.cpp. No page tables
are changed: the files-service boundary deliberately stops admitted fork calls
before allocation. This covers both eager and COW admission, not guest runtime.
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
    source = (ROOT / "src/kernel/runtime/tasks.cpp").read_text()
    records = source[source.index("constexpr u64 user_base"):
                     source.index("enum class ipc_v1_call_state")]
    # This fixture deliberately stops at the files-service admission boundary.
    # Keep its explicit small completion pool; allocation/reaping of the real
    # object_table is exercised by the separate capacity production fixtures.
    declaration = 'object_table<completion_record, completion_capacity> completions;'
    if records.count(declaration) != 1:
        raise AssertionError('Expected the production completion-table declaration')
    records = records.replace(declaration, 'completion_record completions[16];')
    for name in ("ipc_v1_grant_handle_record", "ipc_v1_grant_mapping_record", "fork_copy_transaction"):
        records += definition(source, "struct " + name + " {") + ";\n"
    start = source.index("constexpr i64 fork_async_result =")
    records += source[start:source.index(";", start) + 1] + "\n"
    implementation = "\n".join(definition(source, signature) for signature in (
        "vma::map& process_areas(process_record* process) {",
        "thread_record& main_thread(process_record* process) {",
        "process_record* task_by_pid(u64 pid) {",
        "bool pinned_range(process_record* process, u64 begin, u64 end) {",
        "i64 ipc_v1_grant_preflight(u32 slot, u64 holder) {",
        "i64 ipc_v1_grant_close_status(u32 slot) {",
        "i64 ipc_v1_grant_release_status(u32 slot, u64 holder) {",
        "bool fork_admission_open(const process_record& process) {",
        "i64 prepare_fork(interrupt_frame* frame) {",
    ))
    with tempfile.TemporaryDirectory(prefix="xos_grant_lifecycle_") as temporary:
        directory = Path(temporary)
        (directory / "grant_records.inc").write_text(records)
        (directory / "grant_implementation.inc").write_text(implementation)
        for cow in (0, 1):
            binary = directory / f"grant_lifecycle_{cow}"
            flags = ['-O1', '-g', '-fsanitize=address,undefined', '-fno-sanitize-recover=all',
                     '-fno-omit-frame-pointer'] if args.sanitize else ['-O2']
            subprocess.run([os.environ.get("CXX", "c++"), "-std=c++20", *flags, "-Wall", "-Wextra",
                            "-Werror", "-Wconversion", "-Wshadow", "-DXOS_COW1_PROBE=0",
                            "-DXOS_VM1_PROBE=0", f"-DXOS_COW_FORK={cow}",
                            "-I", str(directory), "-I", str(ROOT / "src/kernel"),
                            "-I", str(ROOT / "src/kernel/include"), "-I", str(ROOT / "src/shared/include"),
                            str(ROOT / "tests/fixtures/ipc_v1_grant/grant_lifecycle_host.cpp"),
                            "-o", str(binary)], check=True)
            environment = os.environ.copy()
            if args.sanitize:
                # LeakSanitizer cannot inspect this executor under ptrace.
                environment['ASAN_OPTIONS'] = environment.get('ASAN_OPTIONS', '') + ':detect_leaks=0'
            subprocess.run([str(binary)], check=True, env=environment)


if __name__ == "__main__":
    main()
