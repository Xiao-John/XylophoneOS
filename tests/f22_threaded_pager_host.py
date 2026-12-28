#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Run production pager admission, fault completion and thread-prepare paths.

The fixture substitutes physical storage, VM lease admission, page-table
publication and user-copy accessibility. Records, VMA bookkeeping, CPU-local
scheduler wakes, thread reaping and selected kernel functions/prepare branch
are extracted unchanged. Real COW and CPU exception entry remain covered by
the accompanying native guest.
"""
import argparse
import hashlib
import os
from pathlib import Path
import subprocess
import tempfile

from kernel_process_wait_race_test import definition

ROOT = Path(__file__).resolve().parents[1]


def sources(source):
    records = source[source.index("constexpr u64 user_base"):source.index("struct fork_copy_transaction {")]
    start = source.index("object_table<thread_record, system_thread_capacity> threads;")
    records += source[start:source.index("constinit device_grants::store", start)]
    start = source.index("constexpr u32 scheduler_wake_capacity")
    records += source[start:source.index("cpu_accounting& local_accounting()", start)]
    signatures = (
        "bool thread_on_cpu(const thread_record* thread) {",
        "process_record* task_by_pid(u64 pid) {",
        "vma::map& process_areas(process_record* process) {",
        "bool owns_pager_endpoint(const process_record& owner) {",
        "bool has_pager_mapping(const process_record& owner) {",
        "bool pager_process_live(const process_record* process) {",
        "bool pager_provider_live(const process_record* process) {",
        "bool pager_thread_live(const thread_record& thread, const process_record& owner) {",
        "u32 pager_thread_count(const process_record& owner) {",
        "bool ipc_v1_call_room(u32 count) {",
        "bool ipc_v1_has_ordinary_call_room() {",
        "bool pager_endpoint_bound_to(const ipc_v1_endpoint_record& endpoint, const process_record& client) {",
        "bool pager_client_has_binding(u64 pid, u64 generation) {",
        "bool pager_thread_prepare_allowed(const process_record& owner) {",
        "void pager_reserve_thread(thread_record& thread) {",
        "void pager_release_thread(thread_record& thread) {",
        "void copy_bytes(void* destination, const void* source, u64 length) {",
        "void copy_to_user(u64 destination, const void* source, u64 length) {",
        "u64 page_align_up(u64 address) {",
        "bool valid_header(const thread_header& header, u32 size) {",
        "template<class T> i64 read_thread_request(u64 address, T& request) {",
        "u32 ipc_v1_endpoint_handle_index_position(u64 value) {",
        "bool ipc_v1_endpoint_handle_index_insert(u64 value, u32 slot) {",
        "void ipc_v1_endpoint_handle_index_remove(u64 value) {",
        "void ipc_v1_clear_endpoint_handle(u32 slot) {",
        "ipc_v1_handle_record* ipc_v1_handle_for(u64 value, u64 holder) {",
        "ipc_v1_grant_handle_record* ipc_v1_grant_handle_for(u64 value, u64 holder) {",
        "u32 ipc_v1_free_call_slot() {",
        "u32 pager_endpoint_slot(const process_record& client, u64 binding) {",
        "thread_record* pager_fault_waiter(const ipc_v1_call_record& call, u32 slot) {",
        "void deliver_scheduler_wake(thread_record& thread, i64 result) {",
        "void drain_scheduler_wakes() {",
        "void ready_with(thread_record& thread, i64 result) {",
        "void arm_thread_wait(thread_record& thread) {",
        "void reap_threads() {",
        "void ipc_v1_wake_call(u32 slot, i64 result) {",
        "void ipc_v1_close_endpoint(u32 endpoint_slot, i64 result) {",
        "void pager_close_client_endpoints(const process_record& owner) {",
        "bool page_fault_offer_allowed(const ipc_v1_endpoint_record& endpoint, const process_record* target, u32 rights) {",
        "bool can_create_pager_endpoint(const process_record& owner) {",
        "i64 map_pager(const vm_pager_request& request) {",
        "bool queue_pager_fault(u64 fault_address, bool write) {",
        "bool pager_source_page(u64 address, u64& physical) {",
        "i64 pager_grant_source(u64 value, u32 page_index, u64& physical) {",
    )
    implementation = "\n".join(definition(source, signature) for signature in signatures)
    start = source.index("enum class pager_reply_kind {")
    implementation += source[start:source.index("i64 pager_supply_page(", start)]
    implementation += "void* prepare_syscall(interrupt_frame* frame) {\n"
    implementation += "i64 result = process_error_invalid; const u64 first = frame->first, second = frame->second;\n"
    implementation += "switch (frame->result) {\n" + definition(source, "case sys_thread_prepare: {")
    implementation += "default: break; } frame->result = static_cast<u64>(result); return frame; }\n"
    return records, implementation


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--sanitize", action="store_true")
    args = parser.parse_args()
    kernel = ROOT / "src/kernel/runtime/tasks.cpp"
    fixture = ROOT / "tests/fixtures/file_pager/threaded_pager_host.cpp"
    before = [hashlib.sha256(path.read_bytes()).hexdigest() for path in (kernel, fixture)]
    records, implementation = sources(kernel.read_text())
    with tempfile.TemporaryDirectory(prefix="xos_threaded_pager_") as temporary:
        folder = Path(temporary)
        (folder / "pager_records.inc").write_text(records)
        (folder / "pager_implementation.inc").write_text(implementation)
        binary = folder / "pager_host"
        flags = ["-O1", "-g", "-fsanitize=address,undefined", "-fno-sanitize-recover=all"] if args.sanitize else ["-O2"]
        subprocess.run([os.environ.get("CXX", "c++"), "-std=c++20", *flags, "-Wall", "-Wextra", "-Werror",
                        "-Wconversion", "-Wshadow", "-Wno-unused-function", "-Wno-unused-variable",
                        "-DXOS_COW1_PROBE=0", "-DXOS_VM1_PROBE=0",
                        "-I", str(folder), "-I", str(ROOT / "src/kernel"),
                        "-I", str(ROOT / "src/kernel/include"), "-I", str(ROOT / "src/shared/include"),
                        str(fixture), "-o", str(binary)], check=True)
        environment = os.environ.copy()
        if args.sanitize:
            # LeakSanitizer cannot enumerate threads in the ptraced executor.
            environment["ASAN_OPTIONS"] = environment.get("ASAN_OPTIONS", "") + ":detect_leaks=0"
        subprocess.run([str(binary)], check=True, env=environment)
    assert before == [hashlib.sha256(path.read_bytes()).hexdigest() for path in (kernel, fixture)]


if __name__ == "__main__":
    main()
