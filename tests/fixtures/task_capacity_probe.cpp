// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#define _POSIX_C_SOURCE 200809L
#include <xos/thread_core.hpp>
#include <xos/resource_capacity.h>
#include <xos/libc_runtime.hpp>
#include <fcntl.h>
#include <errno.h>
#include <unistd.h>
#include <stdio.h>
using namespace xos;
#ifndef XOS_CAPACITY_THREAD_LIMIT
#define XOS_CAPACITY_THREAD_LIMIT 32
#endif
namespace {
constexpr u32 selected_threads = XOS_CAPACITY_THREAD_LIMIT;
static_assert(selected_threads == 32 || selected_threads == 128);
#if XOS_CAPACITY_THREAD_LIMIT == 128
#include "task_capacity_child.inc"
#endif
u32 gate;
__thread u64 tls_value = 17;
[[noreturn]] void fail(const char* label, i64 value = 0) {
    sdk::print("CAPACITY_FAIL "); sdk::print(label); sdk::print(" result=");
    sdk::signed_decimal(value); sdk::print("\n"); sdk::exit(92);
}
void require(bool good, const char* label, i64 value = 0) { if (!good) fail(label, value); }
u32 image_id(const char* name) {
    for (u32 i = 1; i < 128; ++i) {
        image_info info{};
        if (sdk::syscall(sys_image_info, i, reinterpret_cast<u64>(&info)) != 0) break;
        if (sdk::equal(name, info.name)) return i;
    }
    fail("image_missing");
}
void launch_hello() {
    const char* args[]{"hello"};
    const auto pid = sdk::spawn(image_id("hello"), 1, args);
    require(pid > 0, "hello_load", pid);
    process_status status{};
    require(sdk::wait(static_cast<u64>(pid), status) == 0 && status.outcome == process_outcome::exited && status.code == 0,
            "hello_image_exit");
}
void process_capacity() {
    resource_limits limits{};
    require(sdk::query_resource_limits(limits) == 0 && limits.processes == XOS_PROCESS_CAPACITY &&
            limits.pid == static_cast<u64>(sdk::syscall(6)) && limits.image_generation == 1,
            "kernel_capacity_query");
    for (u32 i = 0; i < 8; ++i) sdk::yield();
    const auto baseline = sdk::stats();
    require(baseline.tasks < limits.processes, "process_capacity_baseline");
    const u32 count = limits.processes - baseline.tasks;
    u64 children[XOS_PROCESS_CAPACITY]{};
    const u32 spin = image_id("spin"); const char* args[]{"capacity_child"};
    for (u32 i = 0; i < count; ++i) {
        const i64 result = sdk::spawn(spin, 1, args);
        require(result > 0, "process_full_growth", result);
        children[i] = static_cast<u64>(result);
    }
    const auto full = sdk::stats();
    require(full.tasks == limits.processes && full.completions == baseline.completions + count,
            "process_declared_limit", full.tasks);
    for (u32 i = 0; i < 3; ++i)
        require(sdk::syscall(sys_process_create, 7) == process_error_resources, "process_overflow");
    const auto rejected = sdk::stats();
    require(rejected.tasks == full.tasks && rejected.completions == full.completions &&
            rejected.free_pages == full.free_pages, "process_overflow_atomicity");

    const u64 stale = children[0];
    require(sdk::syscall(sys_process_cancel, stale) == 0, "process_reuse_cancel");
    process_status status{};
    require(sdk::wait(stale, status) == 0 && status.outcome == process_outcome::killed, "process_reuse_wait");
    for (u32 i = 0; i < 4; ++i) sdk::yield();
    const i64 replacement = sdk::spawn(spin, 1, args);
    require(replacement > 0 && static_cast<u64>(replacement) > stale, "process_slot_new_identity", replacement);
    children[0] = static_cast<u64>(replacement);
    require(sdk::syscall(sys_process_cancel, stale) == process_error_denied &&
            sdk::syscall(sys_process_abort, stale) == process_error_denied &&
            sdk::wait_flags(stale, status, process_wait_nonblocking) == process_error_denied,
            "stale_process_identity_denied");
    for (u32 i = 0; i < count; ++i) {
        require(sdk::syscall(sys_process_cancel, children[i]) == 0, "full_process_cancel");
        require(sdk::wait(children[i], status) == 0 && status.outcome == process_outcome::killed,
                "full_process_wait");
    }
    for (u32 i = 0; i < 8; ++i) sdk::yield();
    const auto after = sdk::stats();
    require(after.tasks == baseline.tasks && after.completions == baseline.completions &&
            after.free_pages == baseline.free_pages, "full_process_exact_reclaim");
    sdk::print("CAPACITY_PASS process_limit="); sdk::decimal(limits.processes);
    sdk::print(" concurrent_children="); sdk::decimal(count);
    sdk::print(" overflow_atomic stale_pid_denied exact_reclaim\n");
}
void files() {
    require(sysconf(_SC_OPEN_MAX) == XOS_DESCRIPTOR_CAPACITY, "open_max");
    int independent[48]{};
    for (u32 i = 0; i < 48; ++i) {
        char name[24]; (void)snprintf(name, sizeof(name), "/cap%02u", i);
        independent[i] = open(name, O_CREAT | O_TRUNC | O_RDWR | O_CLOEXEC, 0666);
        require(independent[i] >= 0, "distinct_open", errno);
        const char byte = static_cast<char>('A' + i % 26);
        require(write(independent[i], &byte, 1) == 1, "distinct_write", errno);
    }
    for (u32 i = 0; i < 48; ++i) {
        char byte = 0;
        require(lseek(independent[i], 0, SEEK_SET) == 0 && read(independent[i], &byte, 1) == 1 && byte == static_cast<char>('A' + i % 26),
                "distinct_read");
        require(fcntl(independent[i], F_GETFD) == FD_CLOEXEC, "cloexec");
    }
    const int seed = independent[0];
    const int high = dup2(seed, XOS_DESCRIPTOR_CAPACITY - 1);
    require(high == XOS_DESCRIPTOR_CAPACITY - 1, "high_alias", errno);
    require(fcntl(high, F_GETFD) == 0 && lseek(high, 0, SEEK_SET) == 0, "alias_flags");
    char byte = 0;
    require(read(seed, &byte, 1) == 1 && byte == 'A' && lseek(high, 0, SEEK_CUR) == 1, "alias_offset");
    require(close(high) == 0, "alias_close");
    for (u32 i = 1; i < 48; ++i) require(close(independent[i]) == 0, "distinct_close");
    int aliases[XOS_DESCRIPTOR_CAPACITY]{}; u32 count = 0;
    for (;;) {
        const int next = dup(seed);
        if (next < 0) { require(errno == EMFILE, "exhaustion_errno", errno); break; }
        require(count < XOS_DESCRIPTOR_CAPACITY, "fd_ceiling"); aliases[count++] = next;
    }
    require(count >= XOS_DESCRIPTOR_CAPACITY - 4, "full_fd_budget", count);
    require(open("/cap00", O_RDWR | O_TRUNC) < 0 && errno == EMFILE, "full_open_preserves_file");
    for (u32 i = 0; i < count; ++i) require(close(aliases[i]) == 0, "alias_cleanup");
    require(lseek(seed, 0, SEEK_SET) == 0 && read(seed, &byte, 1) == 1 && byte == 'A', "no_failed_truncate");
    require(close(seed) == 0, "seed_close");
    const int reused = open("/cap00", O_RDONLY);
    require(reused == seed && close(reused) == 0, "fd_reuse");
    sdk::print("CAPACITY_PASS independent_files=48 high_fd="); sdk::decimal(XOS_DESCRIPTOR_CAPACITY - 1);
    sdk::print(" exhaustion_reuse_cloexec_alias\n");
}
u64 worker(void* argument) {
    const u64 index = reinterpret_cast<u64>(argument);
    require(tls_value == 17, "worker_tls_template"); tls_value = 1000 + index;
    thread_info info{};
    require(thread::info(info) == 0 && info.stack_top - info.stack_bottom == thread_stack_min,
            "worker_stack_info");
    if (selected_threads == 128) {
        require(info.stack_bottom >= thread_extended_arena_begin && info.stack_top <= thread_extended_arena_end &&
                info.thread_pointer >= thread_extended_arena_begin, "worker_high_layout");
        require(sdk::syscall(sys_process_tls, info.pid, info.thread_pointer,
                            static_cast<u64>(process_tls_mode::current_thread)) == 0, "worker_high_tls_install");
        require(sdk::syscall(sys_thread_info, info.stack_bottom - 16) == thread_error_address,
                "worker_unmapped_guard_copyout");
    }
    while (!__atomic_load_n(&gate, __ATOMIC_ACQUIRE)) {
        const i64 result = thread::wait(&gate, 0);
        require(result == 0 || result == thread_value_changed, "worker_wait", result);
    }
    require(tls_value == 1000 + index, "worker_tls_isolation");
    return 100 + index;
}
#if XOS_CAPACITY_THREAD_LIMIT == 128
void extended_child_teardown() {
    const char* modes[]{"guard", "cancel"};
    for (const char* mode : modes) {
        for (u32 i = 0; i < 8; ++i) sdk::yield();
        const auto baseline = sdk::stats();
        thread_stats before{};
        require(sdk::syscall(sys_thread_stats, reinterpret_cast<u64>(&before)) == 0, "child_baseline_threads");
        const char* args[]{"capacity_child", mode};
        const i64 pid = sdk::spawn_buffer("cap_child", capacity_child, sizeof(capacity_child), 2, args);
        require(pid > 0, "extended_child_spawn", pid);
        if (sdk::equal(mode, "cancel")) {
            const u64 deadline = thread::clock() + 10000000000ull;
            thread_stats live{};
            do {
                require(thread::clock() < deadline, "extended_child_capacity_timeout");
                sdk::yield();
                require(sdk::syscall(sys_thread_stats, reinterpret_cast<u64>(&live)) == 0, "child_live_threads");
            } while (live.threads != before.threads + 128);
            require(sdk::syscall(sys_process_cancel, static_cast<u64>(pid)) == 0, "extended_process_cancel");
        }
        process_status status{};
        require(sdk::wait(static_cast<u64>(pid), status) == 0, "extended_child_wait");
        if (sdk::equal(mode, "guard")) {
            const u64 expected = thread_extended_arena_begin + 2 * thread_slot_bytes - thread_stack_min - 8;
            require(status.outcome == process_outcome::faulted && status.vector == 14 && status.address == expected,
                    "extended_guard_fault_outcome", static_cast<i64>(status.address));
            sdk::print("CAPACITY_PASS extended_guard_fault pid="); sdk::decimal(status.pid);
            sdk::print(" address="); sdk::decimal(status.address); sdk::print("\n");
        } else require(status.outcome == process_outcome::killed, "extended_cancel_outcome");
        for (u32 i = 0; i < 8; ++i) sdk::yield();
        const auto after = sdk::stats();
        thread_stats final{};
        require(sdk::syscall(sys_thread_stats, reinterpret_cast<u64>(&final)) == 0 &&
                final.threads == before.threads && final.reserved == before.reserved && final.results == before.results &&
                after.tasks == baseline.tasks && after.completions == baseline.completions &&
                after.free_pages == baseline.free_pages, "extended_child_exact_reclaim");
    }
    sdk::print("CAPACITY_PASS extended_child_guard_and_cancel threads=128 exact_reclaim\n");
}
#endif
}
extern "C" int xos_user_main(const startup_info* startup) {
    // The trusted bootstrap supervisor enters without a loader startup block.
    // Describe only its existing stdio routes. libc obtains the authenticated
    // Files channels from sys_ipc_handles; this local data grants no authority.
    require(startup == nullptr, "bootstrap_entry");
    const char* arguments[]{"task_capacity", nullptr};
    const startup_info bootstrap{startup_magic, 1, sizeof(startup_info), 1, 3,
        reinterpret_cast<u64>(arguments), {0, 1, 2}, 0};
    const int initialized = xos_libc_init(&bootstrap);
    require(initialized == 0, "bootstrap_libc_init", initialized);
    files(); launch_hello(); process_capacity();
    // A completed child can still be awaiting the next reaper turn. Stabilize
    // before comparing the owned object counts across the expansion exercise.
    for (u32 i = 0; i < 8; ++i) sdk::yield();
    thread_stats baseline{};
    require(sdk::syscall(sys_thread_stats, reinterpret_cast<u64>(&baseline)) == 0, "baseline_stats");
    u64 children[12]{};
    const u32 spin = image_id("spin"); const char* args[]{"capacity_child"};
    for (auto& child : children) {
        const i64 result = sdk::spawn(spin, 1, args);
        require(result > 0, "process_growth", result); child = static_cast<u64>(result);
    }
    require(thread::enable() == 0 &&
            (selected_threads == 128 ? thread::configure_extended(selected_threads) : thread::configure(selected_threads)) == 0,
            "configure_after_legacy_crt");
    resource_limits effective{};
    require(sdk::query_resource_limits(effective) == 0 && effective.process_threads == selected_threads &&
            ((effective.flags & XOS_RESOURCE_EXTENDED_THREADS) != 0) == (selected_threads == 128), "selected_thread_limits");
    if (selected_threads == 128) {
        thread_prepare_request request{{1, sizeof(request), 0}, thread_stack_min, 16, 0};
        thread_reservation reserved{};
        require(sdk::syscall(sys_thread_prepare, reinterpret_cast<u64>(&request), reinterpret_cast<u64>(&reserved)) == 0 &&
                reserved.tls_begin >= thread_extended_arena_begin, "extended_reservation");
        require(sdk::syscall(sys_thread_abort, reserved.tid) == 0 &&
                sdk::syscall(sys_thread_abort, reserved.tid) == thread_error_not_found, "extended_reservation_abort");
    }
    u64 tids[selected_threads - 1]{};
    for (u64 i = 0; i < selected_threads - 1; ++i) require(thread::create(tids[i], worker, reinterpret_cast<void*>(i), thread_stack_min) == 0,
                                        "thread_growth", static_cast<i64>(i));
    u64 overflow = 0;
    require(thread::create(overflow, worker, nullptr, thread_stack_min) == process_error_resources, "thread_ceiling");
    require(thread::configure(16) == process_error_state, "prepared_budget_fixed");
    thread_stats stats{};
    require(sdk::syscall(sys_thread_stats, reinterpret_cast<u64>(&stats)) == 0 && stats.processes >= 14 && stats.threads >= selected_threads + 12,
            "global_live_capacity", stats.threads);
    sdk::print("CAPACITY_PASS concurrent_children=12 process_threads="); sdk::decimal(selected_threads);
    sdk::print(" global_processes="); sdk::decimal(stats.processes);
    sdk::print(" global_threads="); sdk::decimal(stats.threads); sdk::print("\n");
    __atomic_store_n(&gate, 1u, __ATOMIC_RELEASE); (void)thread::wake(&gate, selected_threads);
    for (u64 i = 0; i < selected_threads - 1; ++i) {
        u64 result = 0;
        require(thread::join(tids[i], result) == 0 && result == 100 + i, "worker_join");
    }
    u64 result = 0; require(thread::join(tids[0], result) == thread_error_not_found, "stale_tid");
    for (const auto child : children) {
        require(sdk::syscall(sys_process_cancel, child) == 0, "child_cancel");
        process_status status{};
        require(sdk::wait(child, status) == 0 && status.outcome == process_outcome::killed, "child_wait");
    }
    u64 reused = 0;
    require(thread::create(reused, worker, nullptr, thread_stack_min) == 0 && reused != tids[0], "tid_reuse_generation");
    require(thread::join(reused, result) == 0 && result == 100, "reused_join");
    if (selected_threads == 128) {
        __atomic_store_n(&gate, 0u, __ATOMIC_RELEASE);
        for (u64 i = 0; i < selected_threads - 1; ++i) {
            require(thread::create(tids[i], worker, reinterpret_cast<void*>(i), thread_stack_min, i % 2 == 0) == 0,
                    "extended_detached_create");
            if (i % 2) require(thread::detach(tids[i]) == 0, "extended_detach");
        }
        require(thread::create(overflow, worker, nullptr, thread_stack_min) == process_error_resources,
                "extended_detached_ceiling");
        __atomic_store_n(&gate, 1u, __ATOMIC_RELEASE); (void)thread::wake(&gate, selected_threads);
    }
    launch_hello();
    thread_stats after{};
    bool recovered = false;
    for (u32 i = 0; i < 128; ++i) {
        sdk::yield();
        require(sdk::syscall(sys_thread_stats, reinterpret_cast<u64>(&after)) == 0, "after_stats");
        if (after.processes == baseline.processes && after.threads == baseline.threads &&
            after.results == baseline.results && after.reserved == baseline.reserved &&
            after.process_kernel_stack_pages == baseline.process_kernel_stack_pages &&
            after.process_user_pages == baseline.process_user_pages && after.free_pages == baseline.free_pages) {
            recovered = true; break;
        }
    }
    require(recovered, "process_thread_owned_counts_recovered",
            static_cast<i64>(baseline.free_pages) - after.free_pages);
#if XOS_CAPACITY_THREAD_LIMIT == 128
    sdk::print("CAPACITY_PASS extended_threads=128 tls_stack_guard join_detach_abort exact_reclaim\n");
    extended_child_teardown();
#endif
    sdk::print("CAPACITY_PASS recovered_processes="); sdk::decimal(after.processes);
    sdk::print(" recovered_threads="); sdk::decimal(after.threads);
    sdk::print(" reserved="); sdk::decimal(after.reserved); sdk::print(" results="); sdk::decimal(after.results);
    sdk::print("\nCAPACITY_PASS process_thread_reap_reuse_and_loader\nCAPACITY_ALL_PASS\n");
    xos_libc_finish();
    return 0;
}
