// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <initializer_list>
#include <xos/audio_abi.hpp>
#include <xos/device_abi.hpp>
#include <xos/ipc_v1.hpp>
#include <xos/memory.hpp>
#include "core/anonymous_reservations.hpp"
#include "core/cpu_accounting.hpp"
#include "core/object_table.hpp"
#include "core/stream_lease.hpp"
#include "core/thread_lifecycle.hpp"
#include "core/user_copyout.hpp"
#include "core/vm_continuation.hpp"
#include "core/vm_pin.hpp"
#include "arch/x86_64/frame.hpp"

namespace xos {
struct host_leaf { u64 space, address, physical; };
host_leaf leaves[64];
u32 references[ipc_v1_max_grants_system], removals, backing_frees;
constexpr u64 physical_base = 0x900000;
memory_result vm_detach_page_in(u64 space, u64 address, u64* physical) {
    for (auto& leaf : leaves) if (leaf.space == space && leaf.address == address) {
        *physical = leaf.physical; leaf = {}; ++removals; return memory_result::none;
    }
    return memory_result::not_mapped;
}
memory_result release_user_page(u64 physical) {
    assert(physical >= physical_base && (physical - physical_base) % page_size == 0);
    const u64 slot = (physical - physical_base) / page_size;
    assert(slot < ipc_v1_max_grants_system && references[slot]);
    if (!--references[slot]) ++backing_frees;
    return memory_result::none;
}
memory_result vm_install_page_in(u64, u64, u64, vm_page_protection) { std::abort(); }
void vm_prune_empty_page_tables_in(u64, u64) {}
}
namespace xos::arch {
[[noreturn]] void halt() { std::abort(); }
namespace {
#include "grant_reference_records.inc"
process_record tasks[4];
thread_record threads[thread_max_total];
process_record* current;
thread_record* current_thread;
process_record* active_process() { return current; }
ipc_v1_grant_record ipc_v1_grants[ipc_v1_max_grants_system];
ipc_v1_grant_handle_record ipc_v1_grant_handles[ipc_v1_max_grants_system * ipc_v1_max_handles_per_process];
ipc_v1_grant_mapping_record ipc_v1_grant_mappings[ipc_v1_max_grant_mappings_system];
anonymous_vm::reservations vm1_probe_regions[4], ipc_v1_close_regions;
bool readable = true, writable = true;
u32 copyouts;
void expire_waiters() {}
bool user_range_ok(u64 address, u64 length, bool write) { return address && length == 40 && (write ? writable : readable); }
void copy_from_user(void* output, u64 input, u64 size) { std::memcpy(output, reinterpret_cast<void*>(input), size); }
void copy_to_user(u64 output, const void* input, u64 size) { ++copyouts; std::memcpy(reinterpret_cast<void*>(output), input, size); }
#include "grant_reference_implementation.inc"

constexpr u64 base = anonymous_vm::arena_begin + 0x100000;
void select(u32 index) { current = &tasks[index]; current_thread = &threads[index]; }
void seed(u32 slot, u64 token, u32 owner = 0) {
    auto& grant = ipc_v1_grants[slot]; grant = {};
    grant.used = true; grant.page_count = 1; grant.length = page_size;
    grant.pages[0] = physical_base + u64{slot} * page_size;
    grant.owner_pid = tasks[owner].pid; grant.owner_generation = 1; grant.budget_mask = 0x24;
    references[slot] = 1;
    ipc_v1_grant_handles[slot * 4] = {true, slot, 1, token, tasks[owner].pid};
}
void mapping(u32 row, u32 process, u32 slot = 0) {
    const u64 address = base + row * page_size;
    auto& owner = tasks[process];
    ipc_v1_grant_mappings[row] = {true, slot, 1, 1, row + 1, owner.pid, address};
    assert(!vm1_probe_regions[process].areas().insert(
        {address, address + page_size, row + 1, vma::kind::shared, 1, true}));
    leaves[row] = {owner.cr3, address, ipc_v1_grants[slot].pages[0]};
    ++references[slot]; ++owner.user_pages;
}
void reset() {
    for (auto& task : tasks) task = {};
    for (auto& thread : threads) thread = {};
    for (auto& grant : ipc_v1_grants) grant = {};
    for (auto& handle : ipc_v1_grant_handles) handle = {};
    for (auto& row : ipc_v1_grant_mappings) row = {};
    for (auto& region : vm1_probe_regions) region.clear();
    for (auto& leaf : leaves) leaf = {};
    for (auto& count : references) count = 0;
    ipc_v1_close_regions.clear(); readable = writable = true; copyouts = removals = backing_frees = 0;
    for (u32 index = 0; index < 4; ++index) {
        auto& task = tasks[index]; task.pid = (index + 1) * 11; task.cr3 = task.pid;
        task.image_generation = 1; task.state = task_state::ready; task.primary_thread_slot = index;
        threads[index].process = &task; threads[index].state = thread_state::running;
    }
    select(0); seed(0, 7);
    ipc_v1_grant_handles[1] = {true, 0, 1, 7, tasks[1].pid};
    mapping(0, 0); mapping(1, 1);
}
ipc_v1_grant_reference_snapshot request(u64 handle = 7) { return {{1, 40, 0}, handle, 0, 0, 0}; }
i64 query(ipc_v1_grant_reference_snapshot& value, u64 flags = 0) {
    return sdk::syscall(sys_ipc_v1, static_cast<u64>(ipc_v1_action::grant_reference_snapshot),
                        reinterpret_cast<u64>(&value), flags);
}
void counts(u32 holders, u32 mappings, u64 handle = 7) {
    ipc_v1_grant_reference_snapshot value{};
    assert(!ipc_v1::query_grant_references(handle, value));
    assert(value.handle == handle && value.holders == holders && value.mappings == mappings && !value.reserved);
}
void denied(ipc_v1_grant_reference_snapshot value, ipc_v1_error error, u64 flags = 0) {
    const auto before = value; const auto copies = copyouts;
    assert(query(value, flags) == static_cast<i64>(error));
    assert(!std::memcmp(&value, &before, sizeof(value)) && copyouts == copies);
}
void observe_and_validate() {
    reset(); counts(2, 2); select(1); counts(2, 2);
    assert(ipc_v1::grant_close(7) == static_cast<i64>(ipc_v1_error::denied));
    // A second handle in the same process is a second live reference, not a
    // second PID; unrelated objects/mappings never inflate this grant's count.
    ipc_v1_grant_handles[2] = {true, 0, 1, 9, tasks[0].pid};
    seed(1, 17, 2); mapping(2, 2, 1); counts(3, 2);
    assert(removals == 0 && references[0] == 3);
    select(3); denied(request(), ipc_v1_error::invalid_handle); select(0);
    for (u32 field = 0; field < 6; ++field) {
        auto value = request();
        if (field == 0) value.header.version = 2;
        else if (field == 1) --value.header.size;
        else if (field == 2) value.header.reserved = 1;
        else if (field == 3) value.holders = 1;
        else if (field == 4) value.mappings = 1;
        else value.reserved = 1;
        denied(value, field == 0 ? ipc_v1_error::unsupported : ipc_v1_error::invalid_argument);
    }
    denied(request(), ipc_v1_error::invalid_argument, 1);
    denied(request(0), ipc_v1_error::invalid_handle);
    denied(request(999), ipc_v1_error::invalid_handle);
    readable = false; denied(request(), ipc_v1_error::address); readable = true;
    writable = false; denied(request(), ipc_v1_error::address); writable = true;
    auto untouched = request(); untouched.holders = 0xfeed;
    assert(ipc_v1::query_grant_references(999, untouched) == static_cast<i64>(ipc_v1_error::invalid_handle) && untouched.holders == 0xfeed);
    current->closing = true; denied(request(), ipc_v1_error::state); current->closing = false;
    assert(removals == 0 && backing_frees == 0);
    std::puts("PASS grant reference snapshot: owned read-only handle, whole-object counts, duplicate references, unrelated exclusion and unchanged output on refusal");
}
void retained_holder_lifetime() {
    reset();
    // A disconnected client still holding its read-only page must remain in
    // the snapshot. A pinned release cannot be mistaken for retirement.
    select(1); assert(current_thread->ipc_v1_pins[0].set(base + page_size + 16, 8));
    assert(ipc_v1::grant_release(7) == static_cast<i64>(ipc_v1_error::busy));
    counts(2, 2); assert(removals == 0 && ipc_v1_grants[0].budget_mask == 0x24);
    current_thread->ipc_v1_pins[0].clear();
    assert(!ipc_v1::grant_release(7)); denied(request(), ipc_v1_error::invalid_handle);
    select(0); counts(1, 1);
    assert(removals == 1 && references[0] == 2 && !backing_frees && tasks[1].user_pages == 0);
    assert(ipc_v1_grants[0].owner_pid == 11 && ipc_v1_grants[0].budget_mask == 0x24);
    assert(!ipc_v1::grant_release(7));
    assert(removals == 2 && !references[0] && backing_frees == 1 && !ipc_v1_grants[0].used);
    denied(request(), ipc_v1_error::invalid_handle);
    seed(0, 27); counts(1, 0, 27); denied(request(), ipc_v1_error::invalid_handle);
    assert(!ipc_v1::grant_release(27));
    std::puts("PASS grant reference snapshot: pinned holder retains both charge and mappings, local releases decrement actual lifecycle, final reference destroys backing, stale token cannot observe reused slot");
}
void owner_first_and_close() {
    reset(); assert(!ipc_v1::grant_release(7));
    select(1); counts(1, 1); assert(ipc_v1_grants[0].owner_pid == 11 && references[0] == 2);
    assert(!ipc_v1::grant_release(7) && backing_frees == 1);
    reset(); ipc_v1_grant_handles[0].rights |= static_cast<u32>(ipc_v1_grant_right::manage);
    assert(!ipc_v1::grant_close(7) && removals == 2 && backing_frees == 1);
    denied(request(), ipc_v1_error::invalid_handle); select(1); denied(request(), ipc_v1_error::invalid_handle);
    std::puts("PASS grant reference snapshot: owner-first local release preserves peer; authorized global close invalidates every handle and mapping");
}
}
}
namespace xos::sdk {
i64 syscall(u64 number, u64 first, u64 second, u64 third) {
    assert(number == sys_ipc_v1);
    arch::interrupt_frame frame{}; frame.first = first; frame.second = second; frame.third = third;
    arch::ipc_v1_syscall(&frame); return static_cast<i64>(frame.result);
}
}
int main() {
    xos::arch::observe_and_validate(); xos::arch::retained_holder_lifetime(); xos::arch::owner_first_and_close();
}
