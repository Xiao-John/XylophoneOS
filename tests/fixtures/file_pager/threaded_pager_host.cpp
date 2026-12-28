// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <xos/audio_abi.hpp>
#include <xos/device_abi.hpp>
#include <xos/ipc_v1_abi.hpp>
#include <xos/memory.hpp>
#include <xos/process_budget_abi.hpp>
#include "core/anonymous_reservations.hpp"
#include "core/cpu_accounting.hpp"
#include "core/execution_domain.hpp"
#include "core/local_vm_update.hpp"
#include "core/scheduler_core.hpp"
#include "core/object_table.hpp"
#include "core/thread_lifecycle.hpp"
#include "core/user_copyout.hpp"
#include "core/vm_continuation.hpp"
#include "core/vm_pin.hpp"
#include "arch/x86_64/frame.hpp"
#include "arch/x86_64/smp.hpp"

namespace xos {
namespace {
struct leaf { u64 physical; bool cow; };
std::map<u64, u32> page_refs;
std::map<std::pair<u64, u64>, leaf> leaves;
u32 allocated, retained, vm_update_attempts, live_vm_updates;
u32 test_cpu, reschedule_count[arch::cpu_capacity];
bool fail_allocation, fail_tables, fail_vm_update;
u64 test_now = 100;
}
namespace clock { u64 monotonic_ns() { return test_now; } }
namespace format { void text(const char*) {} }
void* physical_pointer(u64 physical) { return reinterpret_cast<void*>(physical); }
u64 physical_address(const void* pointer) { return reinterpret_cast<u64>(pointer); }
memory_result allocate_kernel_pages(u32 count, u64* physical) {
    auto* value = std::aligned_alloc(page_size, static_cast<size_t>(count) * page_size);
    assert(value); std::memset(value, 0, static_cast<size_t>(count) * page_size);
    *physical = reinterpret_cast<u64>(value); return memory_result::none;
}
memory_result release_kernel_pages(u64 physical, u32) { std::free(physical_pointer(physical)); return memory_result::none; }
memory_result allocate_page(u64* physical) {
    if (fail_allocation) return memory_result::out_of_memory;
    return allocate_kernel_pages(1, physical);
}
memory_result release_page(u64 physical) { return release_kernel_pages(physical, 1); }
memory_result allocate_user_page(u64* physical) {
    if (fail_allocation) return memory_result::out_of_memory;
    const auto result = allocate_kernel_pages(1, physical);
    page_refs[*physical] = 1; ++allocated; return result;
}
memory_result retain_user_page(u64 physical) { assert(page_refs.contains(physical)); ++page_refs[physical]; ++retained; return memory_result::none; }
memory_result release_user_page(u64 physical) {
    assert(page_refs.contains(physical) && page_refs[physical]);
    if (!--page_refs[physical]) { page_refs.erase(physical); return release_page(physical); }
    return memory_result::none;
}
u32 user_page_references(u64 physical) { return page_refs.contains(physical) ? page_refs[physical] : 0; }
memory_stats memory_status() { memory_stats sample{}; sample.free_pages = 1024; return sample; }
memory_result begin_local_vm_update(u64 space, local_vm_update& update) {
    ++vm_update_attempts;
    assert(!update.root && !live_vm_updates);
    if (fail_vm_update) return memory_result::out_of_memory;
    update = {space, 1, 1, test_cpu}; ++live_vm_updates;
    return memory_result::none;
}
bool end_local_vm_update(local_vm_update& update) {
    if (update.root) { assert(live_vm_updates == 1 && update.cpu == test_cpu); --live_vm_updates; }
    update = {}; return true;
}
bool vm_empty_user_leaf_in(u64 space, u64 address, bool) { return !leaves.contains({space, address}); }
memory_result vm_prepare_page_in(u64, u64, u32*) { return fail_tables ? memory_result::out_of_memory : memory_result::none; }
memory_result vm_install_page_in(u64 space, u64 address, u64 physical, vm_page_protection) {
    assert(!leaves.contains({space, address})); leaves[{space, address}] = {physical, false}; return memory_result::none;
}
void vm_prune_empty_page_tables_in(u64, u64) {}
memory_result query_page_in(u64 space, u64 address, u64* physical, page_permissions* permissions) {
    const auto found = leaves.find({space, address});
    if (found == leaves.end()) return memory_result::not_mapped;
    *physical = found->second.physical; *permissions = {true, false, true}; return memory_result::none;
}
}

namespace xos::arch {
[[noreturn]] void halt() { std::abort(); }
u32 current_cpu_id() { return test_cpu; }
bool request_reschedule(u32 cpu) { assert(cpu < cpu_capacity); ++reschedule_count[cpu]; return true; }
memory_result cow1_install_shared_page(u64 space, u64 address, u64 physical) {
    assert(!leaves.contains({space, address})); leaves[{space, address}] = {physical, true}; return memory_result::none;
}
namespace {
#include "pager_records.inc"
object_table<anonymous_vm::reservations, process_capacity> vm1_probe_regions;
u64 wake_backpressure;
u64 next_tid = 100;
u8 fpu_template[512]{};
bool fail_thread_pages, fail_thread_release;
bool user_range_ok(u64 address, u64, bool) { return address > 4096; }
void commit_user_output() {}
void copy_from_user(void* destination, u64 address, u64 length) { std::memcpy(destination, reinterpret_cast<const void*>(address), length); }
bool budget_admit(const process_record&, process_budget_vector, u64* = nullptr) { return true; }
// F20 checks diagnostic classification/formatting in its own production seam.
i64 pager_pressure(const process_record&, const char*, u32, u64 = 0) {
    return static_cast<i64>(ipc_v1_error::resources);
}
void copy_ipc_payload(void* destination, const void* source, u32 count) { std::memcpy(destination, source, count); }
void ipc_v1_notify_wait_sets() {}
void ipc_v1_try_deliver_queued(u32) {} // Receiving is the explicit fixture boundary.
thread_record* free_thread(process_record*) {
    return threads.find_free([](const thread_record& thread) { return thread.state == thread_state::free; });
}
bool reserve_thread_areas(thread_record&) { return true; }
void release_thread_areas(thread_record&) {}
bool release_thread_range(thread_record&, u64, u64) { assert(live_vm_updates == 1); return !fail_thread_release; }
bool pinned_range(process_record*, u64, u64) { return false; }
bool add_user_page(process_record*, u64, const void*, u64, u64, page_permissions, vma::kind, u64) {
    assert(live_vm_updates == 1); return !fail_thread_pages;
}

#include "pager_implementation.inc"

constexpr u64 mapping = vm_arena_begin + 0x50000000;
constexpr u64 source_address = process_heap_begin;
constexpr i64 stale = static_cast<i64>(ipc_v1_error::stale_token);
constexpr i64 closed = static_cast<i64>(ipc_v1_error::closed);
interrupt_frame frames[16];

void reset(u32 consumer_threads = 3) {
    assert(!live_vm_updates);
    for (auto& core : scheduler_cores) {
        scheduler::wake_record ignored{};
        while (core.wakes.pop(core.cpu_id, ignored) == scheduler::queue_result::success) {}
        core.current_thread = nullptr; core.current_process = nullptr;
    }
    test_cpu = vm_update_attempts = 0; wake_backpressure = 0;
    for (auto& count : reschedule_count) count = 0;
    for (u32 i = 0; i < tasks.capacity; ++i) { tasks.release(i); vm1_probe_regions.release(i); }
    for (u32 i = 0; i < threads.capacity; ++i) threads.release(i);
    for (const auto& page : page_refs) std::free(physical_pointer(page.first));
    page_refs.clear(); leaves.clear(); allocated = retained = 0;
    fail_allocation = fail_tables = fail_thread_pages = fail_thread_release = fail_vm_update = false; test_now = 100;
    for (auto& value : ipc_v1_endpoints) value = {};
    for (auto& value : ipc_v1_handles) value = {};
    for (auto& value : ipc_v1_endpoint_handle_index) value = {};
    for (auto& value : ipc_v1_calls) value = {};
    for (auto& value : ipc_v1_grants) value = {};
    for (auto& value : ipc_v1_grant_handles) value = {};
    ipc_v1_pager_reservations = 0; next_pager_binding = 1;
    ipc_v1_next_wait_order = ipc_v1_next_reply_token = 1;
    for (u32 i = 0; i < 2; ++i) {
        assert(tasks.ensure(i) && vm1_probe_regions.ensure(i));
        tasks[i].pid = i + 10; tasks[i].image_generation = 4;
        tasks[i].cr3 = i + 1; tasks[i].state = task_state::ready;
    }
    tasks[0].threads_enabled = true; tasks[0].thread_limit = 16;
    for (u32 i = 0; i < consumer_threads; ++i) {
        assert(threads.ensure(i)); auto& thread = threads[i];
        thread.process = &tasks[0]; thread.tid = i + 20; thread.arena_slot = i;
        thread.state = thread_state::ready;
        std::memset(&frames[i], static_cast<int>(i + 1), sizeof(frames[i]));
        thread.kernel_rsp = reinterpret_cast<u64>(&frames[i]);
    }
    active_process() = &tasks[0]; active_thread() = &threads[0];
    u64 source = 0; assert(allocate_user_page(&source) == memory_result::none);
    std::memset(physical_pointer(source), 0x5a, page_size);
    leaves[{tasks[1].cr3, source_address}] = {source, false};
    assert(!process_areas(&tasks[1]).insert({source_address, source_address + page_size, 0, vma::kind::heap}));
    allocated = 0;
}

vm_pager_request offer(u32 slot = 0, u64 address = mapping, bool private_mapping = false) {
    auto& endpoint = ipc_v1_endpoints[slot];
    endpoint.used = endpoint.page_fault = true; endpoint.owner_pid = tasks[1].pid;
    endpoint.pager_generation = tasks[1].image_generation;
    ipc_v1_handles[slot] = {true, slot, static_cast<u32>(ipc_v1_right::call), slot + 1u, tasks[0].pid, 0};
    assert(ipc_v1_endpoint_handle_index_insert(slot + 1u, slot));
    return {vm_abi_version, sizeof(vm_pager_request), static_cast<u32>(private_mapping
        ? vm_operation::map_pager_private : vm_operation::map_pager_shared), 0,
        address, 3 * page_size, slot + 1u, 55, 1000, 0};
}

u32 fault(u32 thread_slot, u64 page) {
    test_cpu = tasks[0].scheduler_cpu;
    active_process() = &tasks[0]; active_thread() = &threads[thread_slot];
    active_thread()->state = thread_state::running;
    assert(queue_pager_fault(mapping + page * page_size + thread_slot, false));
    return active_thread()->ipc_v1_call_slot;
}
u64 deliver(u32 slot) {
    auto& call = ipc_v1_calls[slot]; assert(call.state == ipc_v1_call_state::queued);
    call.state = ipc_v1_call_state::delivered; call.receiver_pid = tasks[1].pid;
    call.reply_token = ipc_v1_next_reply_token++; return call.reply_token;
}
i64 supply(u64 token, pager_reply_kind kind = pager_reply_kind::copy, u64 source = source_address) {
    test_cpu = tasks[1].scheduler_cpu; active_process() = &tasks[1];
    return pager_complete_fault(token, kind, source);
}

void admission() {
    reset(3); const auto request = offer();
    assert(map_pager(request) == static_cast<i64>(mapping));
    assert(ipc_v1_pager_reservations == 3 && ipc_v1_has_ordinary_call_room());
    for (u32 i = 0; i < 3; ++i) assert(threads[i].pager_call_reserved);
    assert(!can_create_pager_endpoint(tasks[0]) && can_create_pager_endpoint(tasks[1]));
    const auto second = offer(1, mapping + 4 * page_size);
    assert(map_pager(second) == static_cast<i64>(second.address) && ipc_v1_pager_reservations == 3);
    ipc_v1_close_endpoint(0, closed); assert(ipc_v1_pager_reservations == 3);
    ipc_v1_close_endpoint(1, closed); assert(!ipc_v1_pager_reservations);
    for (u32 i = 0; i < 3; ++i) assert(!threads[i].pager_call_reserved);

    reset(9); const auto too_many = offer();
    assert(map_pager(too_many) == vm_error_resources && !ipc_v1_pager_reservations);
    assert(ipc_v1_handles[0].used && !ipc_v1_endpoints[0].binding && !process_areas(active_process()).find(mapping).end);
    reset(4); const auto full = offer();
    for (u32 i = 0; i < 29; ++i) ipc_v1_calls[i].state = ipc_v1_call_state::queued;
    assert(map_pager(full) == vm_error_resources && ipc_v1_handles[0].used && next_pager_binding == 1);
    ipc_v1_calls[28] = {};
    assert(map_pager(full) == static_cast<i64>(mapping));
    assert(!ipc_v1_has_ordinary_call_room() && !pager_thread_prepare_allowed(tasks[0]));
    ipc_v1_calls[27] = {}; assert(pager_thread_prepare_allowed(tasks[0]));
    std::puts("F22_THREADED_HOST admission=ok");
}

i64 prepare() {
    test_cpu = tasks[0].scheduler_cpu; active_process() = &tasks[0];
    thread_prepare_request request{{thread_abi_version, sizeof(thread_prepare_request), 0}, thread_stack_min, page_size, 0};
    thread_reservation output{};
    interrupt_frame frame{}; frame.result = sys_thread_prepare;
    frame.first = reinterpret_cast<u64>(&request); frame.second = reinterpret_cast<u64>(&output);
    prepare_syscall(&frame); return static_cast<i64>(frame.result);
}
void thread_reservations() {
    reset(7); assert(map_pager(offer()) == static_cast<i64>(mapping));
    fail_vm_update = true;
    assert(prepare() == thread_error_memory && ipc_v1_pager_reservations == 7 && pager_thread_count(tasks[0]) == 7);
    fail_vm_update = false;
    fail_allocation = true;
    assert(prepare() == thread_error_memory && ipc_v1_pager_reservations == 7 && pager_thread_count(tasks[0]) == 7);
    fail_allocation = false; fail_thread_pages = true;
    assert(prepare() == thread_error_memory && ipc_v1_pager_reservations == 7 && pager_thread_count(tasks[0]) == 7);
    fail_thread_pages = false;
    assert(!prepare() && ipc_v1_pager_reservations == 8 && pager_thread_count(tasks[0]) == 8);
    const u32 attempts = vm_update_attempts;
    assert(prepare() == process_error_resources && ipc_v1_pager_reservations == 8);
    assert(vm_update_attempts == attempts); // Pager capacity fails before the VM lease.
    auto& worker = threads[7];
    assert(worker.state == thread_state::reserved && worker.pager_call_reserved);
    worker.state = thread_state::dead;
    fail_vm_update = true; reap_threads();
    assert(worker.kernel_stack_top && !worker.reaped && ipc_v1_pager_reservations == 8);
    fail_vm_update = false; fail_thread_release = true; reap_threads();
    assert(worker.kernel_stack_top && !worker.reaped && ipc_v1_pager_reservations == 8);
    fail_thread_release = false; reap_threads(); reap_threads();
    assert(!worker.kernel_stack_top && worker.reaped && !live_vm_updates);
    assert(ipc_v1_pager_reservations == 7);
    ipc_v1_close_endpoint(0, closed); assert(!ipc_v1_pager_reservations);
    std::puts("F22_THREADED_HOST prepare_rollback_limit_release=ok");
}

void same_page() {
    reset(); active_process() = nullptr; active_thread() = nullptr;
    tasks[0].scheduler_cpu = 2; tasks[1].scheduler_cpu = 1;
    for (auto& thread : threads) if (thread.process == &tasks[0]) thread.scheduler_wait.owner_cpu = 2;
    test_cpu = 2; active_process() = &tasks[0]; active_thread() = &threads[0];
    assert(map_pager(offer()) == static_cast<i64>(mapping));
    const u32 first = fault(0, 0), sibling = fault(1, 0), different = fault(2, 1);
    const u64 token = deliver(first), late = deliver(sibling), other = deliver(different);
    const auto before = frames[0]; const auto peer_before = frames[1];
    const auto other_before = frames[2];
    for (u32 i = 0; i < scheduler_wake_capacity; ++i)
        assert(scheduler_cores[2].wakes.push({0, 2, ~u64{0}, 1, 0}) == scheduler::queue_result::success);
    assert(!supply(token) && allocated == 1 && tasks[0].user_pages == 1);
    assert(test_cpu == 1 && threads[0].state == thread_state::blocked && threads[1].state == thread_state::blocked);
    assert(wake_backpressure == 2 && reschedule_count[2] == 2);
    assert(threads[0].wake_generation && threads[1].wake_generation);
    assert(!std::memcmp(&before, &frames[0], sizeof(before)) && !std::memcmp(&peer_before, &frames[1], sizeof(peer_before)));
    test_cpu = 2; drain_scheduler_wakes();
    assert(threads[0].state == thread_state::ready && threads[1].state == thread_state::ready);
    assert(!threads[0].wake_generation && !threads[1].wake_generation);
    assert(threads[2].state == thread_state::blocked && ipc_v1_calls[different].state == ipc_v1_call_state::delivered);
    assert(!std::memcmp(&before, &frames[0], sizeof(before)) && !std::memcmp(&peer_before, &frames[1], sizeof(peer_before)));
    assert(supply(late) == stale && !supply(other) && allocated == 2);
    assert(threads[2].state == thread_state::blocked && threads[2].wake_generation);
    test_cpu = 2; drain_scheduler_wakes();
    assert(threads[2].state == thread_state::ready && !threads[2].wake_generation);
    assert(!std::memcmp(&other_before, &frames[2], sizeof(other_before)));
    assert(process_areas(&tasks[0]).find(mapping).pager_resident == 2);
    std::puts("F22_THREADED_HOST same_page_tokens_frames=ok");
}

void cancellation() {
    reset(); assert(map_pager(offer()) == static_cast<i64>(mapping));
    const u32 first = fault(0, 0), sibling = fault(1, 0), different = fault(2, 1);
    const u64 token = deliver(first), other = deliver(different);
    fail_tables = true;
    assert(supply(token) == static_cast<i64>(ipc_v1_error::resources));
    assert(ipc_v1_calls[first].reply_token == token && threads[1].state == thread_state::blocked && !tasks[0].user_pages);
    fail_tables = false;
    ipc_v1_calls[sibling].deadline_ns = test_now;
    const auto before = frames[1];
    assert(!supply(token));
    assert(threads[0].wait_kind == thread_wait_kind::none && threads[1].wait_kind == thread_wait_kind::file_fault);
    assert(!std::memcmp(&before, &frames[1], sizeof(before)));
    ipc_v1_close_endpoint(0, closed);
    assert(threads[2].state == thread_state::ready && threads[2].wait_kind == thread_wait_kind::file_fault);
    assert(!ipc_v1_pager_reservations && supply(other) == stale);

    reset(); assert(map_pager(offer()) == static_cast<i64>(mapping));
    const auto failed = deliver(fault(0, 0)); const u32 waiting = fault(1, 0);
    assert(!supply(failed, pager_reply_kind::fail, 0));
    assert(threads[1].state == thread_state::blocked && ipc_v1_calls[waiting].state == ipc_v1_call_state::queued);
    pager_close_client_endpoints(tasks[0]);
    assert(!ipc_v1_pager_reservations && ipc_v1_calls[waiting].state == ipc_v1_call_state::free);
    std::puts("F22_THREADED_HOST retry_deadline_close=ok");
}

void shared_source() {
    reset(); assert(map_pager(offer(0, mapping, true)) == static_cast<i64>(mapping));
    const auto token = deliver(fault(0, 0)); fault(1, 0);
    auto& grant = ipc_v1_grants[0];
    grant.used = grant.immutable = true; grant.owner_pid = tasks[1].pid;
    grant.owner_generation = tasks[1].image_generation; grant.page_count = 1;
    grant.pages[0] = leaves[{tasks[1].cr3, source_address}].physical;
    ipc_v1_grant_handles[0] = {true, 0, static_cast<u32>(ipc_v1_grant_right::read_mapping), 77, tasks[1].pid};
    assert(!supply(token, pager_reply_kind::grant, 77));
    assert(retained == 1 && !allocated && leaves.at({tasks[0].cr3, mapping}).cow);
    assert(threads[1].state == thread_state::ready && tasks[0].user_pages == 1);
    std::puts("F22_THREADED_HOST queued_shared_completion=ok");
}
}
}

int main() {
    using namespace xos::arch;
    admission(); thread_reservations(); same_page(); cancellation(); shared_source(); reset();
    std::puts("PASS F22 threaded pager production paths");
}
