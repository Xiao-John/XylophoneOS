// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <initializer_list>
#include <xos/memory.hpp>
#include <xos/clock.hpp>
#include <xos/audio_abi.hpp>
#include <xos/ipc_v1_abi.hpp>
#include <xos/device_abi.hpp>
#include <xos/format.hpp>
#include <xos/syscall.hpp>
#include "core/thread_lifecycle.hpp"
#include "core/execution_domain.hpp"
#include "core/object_table.hpp"
#include "core/anonymous_reservations.hpp"
#include "core/stream_lease.hpp"
#include "core/vm_pin.hpp"
#include "core/vm_continuation.hpp"
#include "core/user_copyout.hpp"
#include "core/cpu_accounting.hpp"
#include "core/scheduler_core.hpp"
#include "core/local_vm_update.hpp"
#include "arch/x86_64/frame.hpp"
namespace xos {
static std::map<u64, u32> allocations;
struct mapping { u64 physical; page_permissions permissions; };
static std::map<std::pair<u64, u64>, mapping> mappings;
static int fail_after = -1;
void* physical_pointer(u64 physical) { return reinterpret_cast<void*>(physical); }
u64 physical_address(const void* pointer) { return reinterpret_cast<u64>(pointer); }
memory_result allocate_kernel_pages(u32 count, u64* physical) {
    if (fail_after == 0) return memory_result::out_of_memory;
    if (fail_after > 0) --fail_after;
    void* data = std::aligned_alloc(page_size, count * page_size);
    assert(data); std::memset(data, 0, count * page_size);
    const u64 token = physical_address(data); assert(!allocations.count(token));
    allocations[token] = count; *physical = token; return memory_result::none;
}
memory_result release_kernel_pages(u64 physical, u32 count) {
    assert(allocations.count(physical) && allocations.at(physical) == count);
    allocations.erase(physical); std::free(physical_pointer(physical)); return memory_result::none;
}
memory_result allocate_page(u64* p) { return allocate_kernel_pages(1, p); }
memory_result allocate_user_page(u64* p) { return allocate_page(p); }
memory_result release_page(u64 p) { return release_kernel_pages(p, 1); }
memory_result release_user_page(u64 p) { return release_page(p); }
memory_stats memory_status() { memory_stats value{}; value.free_pages = 4096; return value; }
u64 create_address_space() { u64 p = 0; (void)allocate_page(&p); return p; }
u64 destroy_address_space(u64 cr3) {
    u64 count = 1;
    for (auto i = mappings.begin(); i != mappings.end();) {
        if (i->first.first == cr3) { release_user_page(i->second.physical); i = mappings.erase(i); ++count; }
        else ++i;
    }
    release_page(cr3); return count;
}
memory_result query_page_in(u64 cr3, u64 address, u64* p, page_permissions* permissions) {
    auto i = mappings.find({cr3, address}); if (i == mappings.end()) return memory_result::not_mapped;
    *p = i->second.physical; *permissions = i->second.permissions; return memory_result::none;
}
memory_result map_page_in(u64 cr3, u64 address, u64 p, page_permissions permissions) {
    assert(!mappings.count({cr3, address})); mappings[{cr3, address}] = {p, permissions}; return memory_result::none;
}
memory_result unmap_page_in(u64 cr3, u64 address, u64* p) {
    auto i = mappings.find({cr3, address}); if (i == mappings.end()) return memory_result::not_mapped;
    *p = i->second.physical; mappings.erase(i); return memory_result::none;
}
void vm_prune_empty_page_tables_in(u64, u64) {}
// Simulated page ownership stays local in this capacity fixture.
memory_result begin_local_vm_update(u64 root, local_vm_update& update) {
    assert(root && !update.root); update = {root, root, 1, 0}; return memory_result::none;
}
bool end_local_vm_update(local_vm_update& update) { update = {}; return true; }
}
namespace xos::platform { bool debug_write(const char*) { return true; } }
namespace xos::clock { u64 monotonic_ns() { return 0; } }
namespace xos::arch {
bool host_reclaim_ready = true;
bool address_space_reclaim_ready(u64, u64, u64) { return host_reclaim_ready; }
[[noreturn]] void halt() { std::abort(); }
u32 current_cpu_id() { return 0; }
bool request_reschedule(u32) { std::abort(); }
u64 create_address_space() { return xos::create_address_space(); }
u64 destroy_address_space(u64 space) { return xos::destroy_address_space(space); }
namespace {
#include "capacity_records.inc"
object_table<process_record, process_capacity> tasks;
object_table<thread_record, system_thread_capacity> threads;
object_table<fork_copy_transaction, process_capacity> fork_copies;
object_table<anonymous_vm::reservations, process_capacity> vm1_probe_regions;
object_table<vm2_failure_injection, process_capacity> vm2_failures;
object_table<vm2_page_transaction, process_capacity> vm2_page_transactions;
endpoint_record endpoints[max_endpoints];
process_record* current;
thread_record* current_thread;
process_record*& active_process() { return current; }
thread_record*& active_thread() { return current_thread; }
bool process_on_cpu(const process_record* process, bool remote_only = false) {
    return !remote_only && current == process;
}
bool thread_on_cpu(const thread_record* thread) { return current_thread == thread; }
u64 next_pid = 1, next_tid = 1;
u32 task_total;
u8 fpu_template[512];
bool reap_pending[process_capacity];
constexpr bool process_trace_enabled = false;
stream_lease input_lease;
bool budget_allowed = true;
bool output_allowed = true;
// The real grant/IOTLB store is tested by dma_isolation_host. Here its retained
// ownership result is the teardown boundary, including CPU-empty quarantine.
struct device_retirement_fixture {
    u64 retained_pid = 0;
    bool retains_process(u64 pid) const { return retained_pid && retained_pid == pid; }
} device_store;
u32 output_copies, output_commits;
u64 checked_output_size;
void release_process_metadata(process_record*);
void collect_vm_metadata();
void copy_bytes(void* to, const void* from, u64 length) { std::memcpy(to, from, length); }
void copy_from_user(void* to, u64 from, u64 length) { std::memcpy(to, reinterpret_cast<void*>(from), length); }
void commit_user_output() { ++output_commits; }
void copy_to_user(u64 to, const void* from, u64 length) {
    ++output_copies; std::memcpy(reinterpret_cast<void*>(to), from, length);
}
bool user_range_ok(u64 address, u64 length, bool write) {
    if (write) checked_output_size = length;
    return address != 0 && (!write || output_allowed);
}
bool budget_admit(process_record&, std::initializer_list<u64>) { return budget_allowed; }
bool pinned_range(process_record*, u64, u64) { return false; }
void ready_with(thread_record&, i64) { std::abort(); }
// No execution bindings are created by this capacity/retirement fixture.
void domain_release(process_record* task) {
    assert(task && (!task->cr3 || host_reclaim_ready));
    assert(!domains.target(task->pid) && !domains.actor(task->pid));
}
[[maybe_unused]] void domain_expire() { std::abort(); }
void release_pc_speaker(process_record*) {}
void revoke_pc_speaker_controller(process_record*) {}
void quarantine_com1(process_record*) {}
void release_channels(u64) {}
bool ipc_v1_revoke_process(u64) { return true; }
void ipc_v1_retry_grant_cleanup() {} // No grant mappings in this capacity fixture.
void device_revoke_process(u64) {}
void revoke_generic_ipc_process(u64) {}
void revoke_ipc_channel(u32, i64) {}
void task_pipe_release_all(process_record*) {}
// All processes in this capacity harness use anonymous memory only.
// The pager's own thread accounting is exercised by f22_threaded_pager_host.
bool owns_pager_endpoint(const process_record&) { return false; }
bool pager_client_has_binding(u64, u64) { return false; }
bool pager_thread_prepare_allowed(const process_record&) { return true; }
void pager_reserve_thread(thread_record&) { std::abort(); }
void pager_release_thread(thread_record& thread) { assert(!thread.pager_call_reserved); }
#include "capacity_implementation.inc"

void select(process_record* task) { current = task; current_thread = task ? &main_thread(task) : nullptr; }
void reset() {
    select(nullptr); fail_after = -1;
    for (auto& task : tasks) destroy_task(&task);
    for (auto& result : completions) result.used = false;
    reap_dead();
    assert(!task_total && allocations.empty() && mappings.empty());
}
i64 configure(u32 limit) {
    thread_capacity_request request{{1, sizeof(request), 0}, limit, 0};
    return capacity_syscall(sys_thread_profile, reinterpret_cast<u64>(&request), thread_profile_configure);
}
i64 configure_extended(u32 limit) {
    thread_capacity_request request{{1, sizeof(request), 0}, limit, 0};
    return capacity_syscall(sys_thread_profile, reinterpret_cast<u64>(&request), thread_profile_extended);
}
i64 legacy_enable() {
    thread_header request{1, sizeof(request), 0};
    return capacity_syscall(sys_thread_profile, reinterpret_cast<u64>(&request));
}
i64 reserve(thread_reservation& output) {
    thread_prepare_request request{{1, sizeof(request), 0}, thread_stack_min, 16, 0};
    return capacity_syscall(sys_thread_prepare, reinterpret_cast<u64>(&request), reinterpret_cast<u64>(&output));
}
void assert_same_areas(const vma::map& expected, const vma::map& actual) {
    assert(expected.size() == actual.size());
    for (u32 index = 0; index < expected.size(); ++index) {
        const auto left = expected.at(index), right = actual.at(index);
        assert(left.begin == right.begin && left.end == right.end && left.owner == right.owner &&
               left.type == right.type && left.protection == right.protection && left.committed == right.committed);
    }
}
void check_tasklist() {
    std::string expected;
    for (auto& task : tasks) {
        copy_name(task.name, "capacity123"); task.ticks = ~u64{0};
        expected += "pid=" + std::to_string(task.pid) + " name=capacity123 state=B ticks=" +
            std::to_string(task.ticks) + "\n";
    }
    if (process_capacity >= 14) assert(expected.size() > 768);
    assert(expected.size() < 128 * process_capacity);
    unsigned char output[128 * process_capacity + 16];
    auto call = [&](u64 length) {
        std::memset(output, 0xa5, sizeof(output));
        output_copies = output_commits = 0; checked_output_size = 0;
        return capacity_syscall(sys_tasklist, reinterpret_cast<u64>(output + 8), length);
    };
    assert(call(expected.size()) == static_cast<i64>(expected.size()));
    assert(output_commits == 1 && output_copies == process_capacity && checked_output_size == expected.size());
    assert(std::memcmp(output + 8, expected.data(), expected.size()) == 0);
    for (u32 i = 0; i < 8; ++i) assert(output[i] == 0xa5);
    for (u64 i = expected.size() + 8; i < sizeof(output); ++i) assert(output[i] == 0xa5);
    assert(call(expected.size() - 1) == sys_error_invalid_argument);
    assert(!output_commits && !output_copies && !checked_output_size);
    for (auto byte : output) assert(byte == 0xa5);
    output_allowed = false;
    assert(call(expected.size()) == sys_error_invalid_argument);
    assert(!output_commits && !output_copies && checked_output_size == expected.size());
    for (auto byte : output) assert(byte == 0xa5);
    output_allowed = true;

    process_record maximal{};
    maximal.state = task_state::building; maximal.pid = 0x7fffffffffffffffull;
    maximal.ticks = ~u64{0}; copy_name(maximal.name, "abcdefghijk");
    char line[128];
    const u32 count = tasklist_line(line, maximal);
    assert(std::string(line, count) == "pid=9223372036854775807 name=abcdefghijk state=B ticks=18446744073709551615\n");
    assert(count == 76);
    std::puts("PASS complete_tasklist_beyond_768_bytes_and_atomic_short_buffer");
}
void run() {
    auto* retained = prepare_task("retained"); assert(retained);
    const u64 retained_root = retained->cr3;
    const u64 retained_tid = main_thread(retained).tid;
    const auto retained_allocations = allocations.size();
    host_reclaim_ready = false;
    destroy_task(retained);
    assert(retained->cr3 == retained_root && retained->state == task_state::building);
    assert(main_thread(retained).tid == retained_tid && task_total == 1);
    assert(allocations.size() == retained_allocations && reap_pending[task_index(retained)]);
    reap_dead();
    assert(retained->cr3 == retained_root && task_total == 1);
    host_reclaim_ready = true;
    reset();
    std::puts("PASS deferred_TLB_retirement_keeps_process_threads_root_and_page_charges");
    auto* device_owner = prepare_task("deviceheld"); assert(device_owner);
    assert(add_user_page(device_owner, user_base, nullptr, 0, 0, {true, false, true}));
    device_owner->budget_mask = 4;
    const u64 device_root = device_owner->cr3, device_tid = main_thread(device_owner).tid;
    const auto device_allocations = allocations.size();
    device_store.retained_pid = device_owner->pid;
    select(device_owner);
    assert(replacement_caller_error() == process_error_busy);
    assert(device_owner->cr3 == device_root && device_owner->user_pages == 1 && device_owner->budget_mask == 4);
    device_store.retained_pid = 0; assert(replacement_caller_error() == 0);
    device_store.retained_pid = device_owner->pid;
    select(nullptr);
    destroy_task(device_owner); reap_dead();
    assert(device_owner->cr3 == device_root && device_owner->user_pages == 1 && device_owner->budget_mask == 4);
    assert(main_thread(device_owner).tid == device_tid && task_total == 1 && allocations.size() == device_allocations);
    assert(reap_pending[task_index(device_owner)] && device_owner->closing && device_owner->state == task_state::dead);
    device_store.retained_pid = 0; // The fixture now reports independently completed device retirement.
    reset();
    std::puts("PASS device_retention_blocks_exec_and_reap_without_losing_root_identity_or_budget");
    auto* queried = prepare_task("query"); assert(queried); select(queried);
    resource_limits limits{};
    limits.version = XOS_RESOURCE_LIMITS_VERSION; limits.size = sizeof(limits);
    assert(!queried->supervisor);
    assert(capacity_syscall(sys_process_stats, reinterpret_cast<u64>(&limits), process_stats_limits) == 0);
    assert(limits.processes == process_capacity && limits.system_threads == system_thread_capacity &&
           limits.completions == completion_capacity && limits.process_threads == 1 &&
           limits.owned_pages == 0 && limits.owned_threads == 1 && limits.flags == 0 &&
           limits.pid == queried->pid && limits.image_generation == 1);
    assert(legacy_enable() == 0);
    assert(capacity_syscall(sys_process_stats, reinterpret_cast<u64>(&limits), process_stats_limits) == 0);
    assert(limits.process_threads == 4 && limits.flags == XOS_RESOURCE_THREADS_ENABLED);
    auto original = limits;
    output_allowed = false;
    assert(capacity_syscall(sys_process_stats, reinterpret_cast<u64>(&limits), process_stats_limits) == process_error_invalid);
    assert(!std::memcmp(&limits, &original, sizeof(limits))); output_allowed = true;
    limits.version = 2; original = limits;
    assert(capacity_syscall(sys_process_stats, reinterpret_cast<u64>(&limits), process_stats_limits) == process_error_invalid);
    assert(!std::memcmp(&limits, &original, sizeof(limits)));
    limits.version = 1; limits.reserved = 1; original = limits;
    assert(capacity_syscall(sys_process_stats, reinterpret_cast<u64>(&limits), process_stats_limits) == process_error_invalid);
    assert(!std::memcmp(&limits, &original, sizeof(limits)));
    limits.reserved = 0; limits.size = 16; original = limits;
    assert(capacity_syscall(sys_process_stats, reinterpret_cast<u64>(&limits), process_stats_limits) == process_error_invalid);
    assert(!std::memcmp(&limits, &original, sizeof(limits)));
    assert(capacity_syscall(sys_process_stats, reinterpret_cast<u64>(&limits), process_stats_limits, 1) == process_error_invalid);
    process_stats legacy_stats{};
    assert(capacity_syscall(sys_process_stats, reinterpret_cast<u64>(&legacy_stats)) == process_error_denied);
    queried->supervisor = true;
    assert(capacity_syscall(sys_process_stats, reinterpret_cast<u64>(&legacy_stats)) == 0 &&
           legacy_stats.tasks == 1 && legacy_stats.completions == 0);
    reset(); std::puts("PASS kernel_capacity_query_caller_scope_format_and_legacy_authority");

    auto* first_process = prepare_task("old_pid"); assert(first_process);
    const u64 old_pid = first_process->pid;
    const u32 reused_slot = slot_index(tasks, first_process);
    destroy_task(first_process); reap_dead();
    auto* second_process = prepare_task("new_pid"); assert(second_process);
    assert(slot_index(tasks, second_process) == reused_slot && second_process->pid > old_pid &&
           task_by_pid(old_pid) == nullptr && task_by_pid(second_process->pid) == second_process);
    reset();
    const u64 saved_pid = next_pid, saved_tid = next_tid;
    next_pid = 0x8000000000000000ull;
    assert(!prepare_task("pid_wrap") && allocations.empty());
    next_pid = saved_pid; next_tid = 0x8000000000000000ull;
    assert(!prepare_task("tid_wrap") && allocations.empty());
    next_tid = saved_tid;
    std::puts("PASS process_identity_slot_reuse_and_no_signed_id_wrap");

    for (u32 i = 0; i < process_capacity; ++i) {
        auto* task = prepare_task("capacity"); assert(task && task->state == task_state::building);
        assert(slot_index(tasks, task) == i && main_thread(task).process == task);
        assert(task->pid && main_thread(task).tid);
    }
    const auto full = allocations.size();
    assert(!prepare_task("overflow") && allocations.size() == full && task_total == process_capacity);
    check_tasklist();
    reset(); std::puts("PASS process_capacity_beyond_eight_exhaustion_reap");

    for (int fail = 0; fail < 7; ++fail) {
        fail_after = fail; assert(!prepare_task("fail"));
        fail_after = -1; reap_dead(); assert(!task_total && allocations.empty());
    }
    auto* task = prepare_task("legacy"); assert(task); select(task);
    assert(legacy_enable() == 0 && task->thread_limit == 4);
    thread_reservation legacy[3]{};
    for (auto& item : legacy) assert(reserve(item) == 0);
    thread_reservation overflow{}; assert(reserve(overflow) == process_error_resources);
    assert(configure(8) == process_error_state);
    for (const auto& item : legacy) assert(capacity_syscall(sys_thread_abort, item.tid) == 0);
    reset(); std::puts("PASS allocation_failure_rollback_and_legacy_four_thread_profile");

    task = prepare_task("rollback"); select(task); assert(configure(32) == 0);
    assert(legacy_enable() == 0 && task->thread_limit == 32 && configure(32) == 0);
    const auto baseline = allocations.size(); const auto original_tid = next_tid;
    const auto baseline_areas = process_areas(task);
    budget_allowed = false; assert(reserve(overflow) == process_error_resources);
    assert(next_tid == original_tid && allocations.size() == baseline); budget_allowed = true;
    assert_same_areas(baseline_areas, process_areas(task));
    for (int fail = 0; fail < 19; ++fail) {
        fail_after = fail; const auto error = reserve(overflow);
        fail_after = -1;
        if (!error) assert(capacity_syscall(sys_thread_abort, overflow.tid) == 0);
        else assert(error == thread_error_memory || error == process_error_resources);
        reap_dead(); assert(current->user_pages == 0 && allocations.size() == baseline);
        assert_same_areas(baseline_areas, process_areas(task));
    }
    reset(); std::puts("PASS thread_growth_failure_budget_deny_and_page_rollback");

    process_record* owners[9]{};
    for (auto& owner : owners) { owner = prepare_task("workers"); assert(owner); select(owner); assert(configure(32) == 0); }
    thread_reservation reservations[8][31]{};
    u32 successes = 0;
    for (u32 i = 0; i < 8; ++i) {
        select(owners[i]);
        for (auto& item : reservations[i]) {
            const auto result = reserve(item);
            if (!result) ++successes;
            else { assert(result == process_error_resources && successes + 9 == system_thread_capacity); break; }
        }
    }
    assert(successes + 9 == system_thread_capacity && successes > 32);
    select(owners[8]); assert(reserve(overflow) == process_error_resources);
    const u64 stale_tid = reservations[0][0].tid;
    select(owners[0]); assert(capacity_syscall(sys_thread_abort, stale_tid) == 0);
    assert(capacity_syscall(sys_thread_abort, stale_tid) == thread_error_not_found);
    select(owners[8]); assert(reserve(overflow) == 0 && overflow.tid != stale_tid);
    reset(); std::puts("PASS global_thread_capacity_beyond_thirty_two_and_tid_safe_reuse");

    for (u32 i = 0; i < completion_capacity; ++i) { auto* item = free_completion(); assert(item); item->used = true; }
    assert(!free_completion());
    completions[completion_capacity / 2].used = false;
    auto* result = free_completion(); assert(result == completions.get(completion_capacity / 2)); result->used = true;
    reset(); std::puts("PASS completion_growth_exhaustion_and_independent_reuse");

    task = prepare_task("old_image"); select(task);
    assert(add_user_page(task, thread_arena_end, nullptr, 0, 0, {true, false, true}));
    assert(configure(32) == thread_error_unsupported && !task->threads_enabled);
    assert(legacy_enable() == 0 && task->thread_limit == 4);
    reset(); std::puts("PASS explicit_arena_conflict_preserves_legacy_image");

    task = prepare_task("reserved_image"); select(task);
    assert(process_areas(task).insert({thread_arena_end, thread_arena_end + page_size, 0,
                                      vma::kind::image}) == 0);
    assert(configure(32) == thread_error_unsupported && !task->threads_enabled);
    assert(legacy_enable() == 0 && task->thread_limit == 4);
    reset(); std::puts("PASS uncommitted_vma_collision_preserves_legacy_profile");

    task = prepare_task("extended"); select(task);
    assert(configure(128) == process_error_invalid && !task->threads_enabled);
    assert(configure_extended(129) == process_error_invalid && !task->threads_enabled);
    assert(configure_extended(3) == process_error_invalid && !task->threads_enabled);
    assert(legacy_enable() == 0 && task->thread_arena_base == thread_arena_begin);
    assert(configure_extended(128) == 0 && task->thread_limit == 128 &&
           task->thread_arena_base == thread_extended_arena_begin);
    assert(configure(32) == 0 && task->thread_arena_base == thread_arena_begin);
    assert(configure_extended(128) == 0 && legacy_enable() == 0 &&
           task->thread_limit == 128 && task->thread_arena_base == thread_extended_arena_begin);
    limits = {}; limits.version = 1; limits.size = sizeof(limits);
    assert(capacity_syscall(sys_process_stats, reinterpret_cast<u64>(&limits), process_stats_limits) == 0);
    assert(limits.process_threads == 128 && limits.owned_threads == 1 &&
           limits.flags == (XOS_RESOURCE_THREADS_ENABLED | XOS_RESOURCE_EXTENDED_THREADS));
    const auto extended_baseline = allocations.size();
    const auto extended_areas = process_areas(task);
    thread_reservation workers[127]{};
    for (u32 index = 0; index < 127; ++index) {
        auto& worker = workers[index];
        assert(reserve(worker) == 0);
        const u64 expected_base = thread_extended_arena_begin + u64{index + 1} * thread_slot_bytes;
        assert(worker.tls_begin == expected_base && worker.tls_end == expected_base + page_size &&
               worker.stack_top == expected_base + thread_slot_bytes &&
               worker.stack_bottom == worker.stack_top - thread_stack_min);
        const auto* record = thread_by_id(worker.tid);
        assert(record && record->arena_slot == index + 1 && record->state == thread_state::reserved);
        u64 physical = 0; page_permissions permissions{};
        assert(query_page_in(task->cr3, worker.tls_begin, &physical, &permissions) == memory_result::none &&
               permissions.user && permissions.writable && !permissions.executable);
        assert(query_page_in(task->cr3, worker.stack_bottom - page_size, &physical, &permissions) == memory_result::not_mapped);
        assert(query_page_in(task->cr3, worker.stack_bottom, &physical, &permissions) == memory_result::none &&
               permissions.user && permissions.writable && !permissions.executable);
    }
    const auto extended_full = allocations.size();
    const auto full_areas = process_areas(task);
    const auto full_tid = next_tid;
    std::memset(&overflow, 0xa5, sizeof(overflow)); const auto untouched = overflow;
    assert(reserve(overflow) == process_error_resources && next_tid == full_tid &&
           allocations.size() == extended_full && !std::memcmp(&overflow, &untouched, sizeof(overflow)));
    assert_same_areas(full_areas, process_areas(task));
    assert(configure_extended(128) == 0 && legacy_enable() == 0);
    assert(configure_extended(127) == process_error_state && configure(32) == process_error_state);
    assert(capacity_syscall(sys_process_stats, reinterpret_cast<u64>(&limits), process_stats_limits) == 0 &&
           limits.owned_threads == 128 && limits.process_threads == 128 &&
           limits.flags == (XOS_RESOURCE_THREADS_ENABLED | XOS_RESOURCE_THREADS_FIXED | XOS_RESOURCE_EXTENDED_THREADS));
    const u64 retired = workers[0].tid;
    for (const auto& worker : workers) assert(capacity_syscall(sys_thread_abort, worker.tid) == 0);
    reap_dead();
    assert(task->user_pages == 0 && allocations.size() == extended_baseline && !thread_by_id(retired));
    assert_same_areas(extended_areas, process_areas(task));
    assert(capacity_syscall(sys_thread_abort, retired) == thread_error_not_found);
    assert(reserve(overflow) == 0 && overflow.tid > retired && overflow.tls_begin == workers[0].tls_begin);
    assert(capacity_syscall(sys_thread_abort, overflow.tid) == 0);
    reset(); std::puts("PASS extended_128_thread_profile_high_arena_guard_overflow_freeze_reclaim");

    task = prepare_task("high_collision"); select(task);
    assert(legacy_enable() == 0);
    assert(process_areas(task).insert({thread_extended_arena_begin, thread_extended_arena_begin + page_size, 0,
                                      vma::kind::image}) == 0);
    assert(configure_extended(128) == thread_error_unsupported && task->threads_enabled &&
           task->thread_limit == 4 && task->thread_arena_base == thread_arena_begin);
    reset(); std::puts("PASS extended_high_vma_collision_preserves_selected_legacy_profile");
}
} }
int main() { xos::arch::run(); }
