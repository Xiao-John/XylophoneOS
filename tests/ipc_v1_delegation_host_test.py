# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Exercise production sys88 consent, allocation and local reference lifetime.

Kernel records, object tables, selected syscall branches and lifecycle functions
are extracted unchanged. Hosted page storage, user-copy accessibility, scheduler
wakeup and wait-set notification are the boundaries. No guest scheduling or grant
mapping/pin behavior is claimed; the separate grant lifecycle tests cover those.
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import subprocess
import tempfile

from kernel_process_wait_race_test import definition

ROOT = Path(__file__).resolve().parents[1]


def sources(source):
    records = source[source.index("constexpr u64 user_base"):
                     source.index("struct fork_copy_transaction {")]
    start = source.index("object_table<thread_record, system_thread_capacity> threads;")
    records += source[start:source.index("constinit device_grants::store", start)]
    names = (
        "process_record* task_by_pid(u64 pid) {",
        "vma::map& process_areas(process_record* process) {",
        "bool owns_pager_endpoint(const process_record& owner) {",
        "bool has_pager_mapping(const process_record& owner) {",
        "bool pager_process_live(const process_record* process) {",
        "bool pager_provider_live(const process_record* process) {",
        "void pager_release_thread(thread_record& thread) {",
        "void copy_bytes(void* destination, const void* source, u64 length) {",
        "void copy_to_user(u64 destination, const void* source, u64 length) {",
        "bool ipc_v1_header_valid(const ipc_v1_header& header, u32 expected) {",
        "u32 ipc_v1_endpoint_handle_index_position(u64 value) {",
        "bool ipc_v1_endpoint_handle_index_insert(u64 value, u32 slot) {",
        "void ipc_v1_endpoint_handle_index_remove(u64 value) {",
        "void ipc_v1_clear_endpoint_handle(u32 slot) {",
        "ipc_v1_handle_record* ipc_v1_handle_for(u64 value, u64 holder) {",
        "u32 ipc_v1_handle_count(u64 pid) {",
        "u32 ipc_v1_handle_limit(u64 pid) {",
        "u32 ipc_v1_object_right_mask(u32 kind) {",
        "bool ipc_v1_delegation_allowed(u64 target_pid, ipc_v1_object_kind kind,",
        "void ipc_v1_consume_delegation(u64 target_pid, u64 received_handle) {",
        "void ipc_v1_revoke_permissions(u64 pid) {",
        "ipc_v1_notification_handle_record* ipc_v1_notification_handle_for(u64 value, u64 holder) {",
        "ipc_v1_wait_set_handle_record* ipc_v1_wait_set_handle_for(u64 value, u64 holder) {",
        "ipc_v1_grant_handle_record* ipc_v1_grant_handle_for(u64 value, u64 holder) {",
        "u32 ipc_v1_allocate_grant_handle(u32 object_slot, u64 holder, u32 rights, u64 delegated_value = 0) {",
        "i64 ipc_v1_destroy_grant(u32 slot) {",
        "u32 ipc_v1_allocate_wait_set_handle(u32 object_slot, u64 holder, u32 rights, u64 badge) {",
        "u32 ipc_v1_allocate_notification_handle(u32 object_slot, u64 holder, u32 rights, u64 badge) {",
        "u32 ipc_v1_free_handle_slot() {",
        "u32 ipc_v1_allocate_handle(u32 endpoint_slot, u64 holder, u32 rights, u64 badge) {",
        "bool pager_endpoint_bound_to(const ipc_v1_endpoint_record& endpoint, const process_record& client) {",
        "bool pager_client_has_binding(u64 pid, u64 generation) {",
        "thread_record* pager_fault_waiter(const ipc_v1_call_record& call, u32 slot) {",
        "void ipc_v1_wake_call(u32 slot, i64 result) {",
        "void ipc_v1_close_endpoint(u32 endpoint_slot, i64 result) {",
        "void pager_close_client_endpoints(const process_record& owner) {",
        "void ipc_v1_close_notification(u32 slot) {",
        "void ipc_v1_close_wait_set(u32 slot) {",
        "void ipc_v1_wake_released_handle(u64 value, thread_wait_kind kind) {",
        "i64 ipc_v1_release_handle(u64 value, ipc_v1_object_kind kind) {",
        "bool ipc_v1_revoke_grants(u64 pid) {",
        "bool ipc_v1_revoke_process(u64 pid) {",
        "bool page_fault_offer_allowed(const ipc_v1_endpoint_record& endpoint, const process_record* target, u32 rights) {",
        "bool can_create_pager_endpoint(const process_record& owner) {",
    )
    implementation = "\n".join(definition(source, signature) for signature in names)
    start = source.index("void* ipc_v1_syscall(interrupt_frame* frame) {")
    branch = "if (action == static_cast<u64>(ipc_v1_action::query_features)) {"
    implementation += source[start:source.index(branch, start)]
    actions = (
        "query_features", "handle_profile", "delegation_authorize", "handle_release", "endpoint_create",
        "endpoint_delegate", "endpoint_close", "grant_delegate", "notification_create",
        "notification_delegate", "notification_close", "wait_set_close",
    )
    for action in actions:
        signature = f"if (action == static_cast<u64>(ipc_v1_action::{action})"
        implementation += definition(source[start:], signature)
    implementation += "frame->rax = static_cast<u64>(result); return frame; }\n"
    return records, implementation


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--sanitize", action="store_true")
    parser.add_argument("--output", type=Path)
    parser.add_argument("--negative-control", action="store_true",
                        help="disable only the extracted consent gate; require the attack assertion to fail")
    args = parser.parse_args()
    records, implementation = sources((ROOT / "src/kernel/arch/x86_64/tasks.cpp").read_text())
    paths = (Path(__file__), ROOT / 'src/kernel/arch/x86_64/tasks.cpp',
             ROOT / 'src/shared/include/xos/ipc_v1_abi.hpp', ROOT / 'tests/fixtures/ipc_v1/delegation_host.cpp')
    snapshot = {str(path.relative_to(ROOT)): hashlib.sha256(path.read_bytes()).hexdigest() for path in paths}
    if args.negative_control:
        old = 'if (!active_process()) return false;\n    if (target_pid == active_process()->pid) return true;'
        if implementation.count(old) != 1:
            raise AssertionError('consent gate signature changed')
        implementation = implementation.replace(old, 'if (!active_process()) return false;\n    if (active_process()) return true;')
    with tempfile.TemporaryDirectory(prefix="xos_delegation_") as temporary:
        directory = args.output or Path(temporary)
        if args.output:
            directory.mkdir(parents=True, exist_ok=False)
        (directory / "delegation_records.inc").write_text(records)
        (directory / "delegation_implementation.inc").write_text(implementation)
        binary = directory / "delegation_host"
        flags = (["-O1", "-g", "-fsanitize=address,undefined", "-fno-sanitize-recover=all",
                  "-fno-omit-frame-pointer"] if args.sanitize else ["-O2"])
        argv = [os.environ.get("CXX", "c++"), "-std=c++20", *flags, "-Wall", "-Wextra", "-Werror",
                "-Wconversion", "-Wshadow", "-DXOS_COW1_PROBE=0", "-DXOS_VM1_PROBE=0",
                "-I", str(directory), "-I", str(ROOT / "src/kernel"),
                "-I", str(ROOT / "src/kernel/include"), "-I", str(ROOT / "src/shared/include"),
                str(ROOT / "tests/fixtures/ipc_v1/delegation_host.cpp"), "-o", str(binary)]
        subprocess.run(argv, check=True)
        environment = os.environ.copy()
        if args.sanitize:
            environment["ASAN_OPTIONS"] = environment.get("ASAN_OPTIONS", "") + ":detect_leaks=0"
        result = subprocess.run([str(binary)], capture_output=True, text=True, env=environment)
        if args.negative_control:
            if result.returncode != -6 or 'no_unsolicited_charge' not in result.stderr:
                raise AssertionError('negative control did not fail at the unsolicited injection assertion')
            print('IPC_V1_DELEGATION_NEGATIVE_CONTROL_REJECTED=SIGABRT')
        else:
            print(result.stdout, end='')
            if result.returncode:
                raise RuntimeError(result.stderr or f'fixture exited {result.returncode}')
        if snapshot != {str(path.relative_to(ROOT)): hashlib.sha256(path.read_bytes()).hexdigest() for path in paths}:
            raise AssertionError('reviewed inputs changed during execution')
        if args.output:
            (directory / 'report.json').write_text(json.dumps({
                'status': 'negative_control_rejected' if args.negative_control else 'passed',
                'guest': 'not_run', 'sanitize': args.sanitize, 'leak_sanitizer': 'disabled' if args.sanitize else 'not_run',
                'inputs': snapshot, 'compile_argv': argv, 'exit_code': result.returncode,
                'stdout': result.stdout, 'stderr': result.stderr,
                'not_covered': ['guest scheduling', 'grant mapping and pins', 'real exec or fork orchestration'],
            }, indent=2) + '\n')


if __name__ == "__main__":
    main()
