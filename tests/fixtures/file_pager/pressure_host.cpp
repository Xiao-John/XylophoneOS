// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <xos/device_abi.hpp>
#include <xos/format.hpp>
#include <xos/ipc_v1_abi.hpp>
#include <xos/memory.hpp>
#include <xos/process_budget_abi.hpp>
#include "core/cpu_accounting.hpp"
#include "arch/x86_64/frame.hpp"
#include "core/thread_lifecycle.hpp"
#include "core/user_copyout.hpp"
#include "core/vm_continuation.hpp"
#include "core/vm_pin.hpp"
#include "core/vm_areas.hpp"

namespace xos {
namespace {
constexpr u64 source_frame = 0x1000, data_frame = 0x2000;
constexpr u64 fault_address = 0x50000000, fault_token = 77, binding = 41;
alignas(page_size) u8 source_bytes[page_size], data_bytes[page_size];
struct pressure_fixture {
    u64 now = 100, rejected_domain = 593;
    u32 free_pages = 9, table_pages = 0, held_tables = 0;
    u32 allocations = 0, retains = 0, releases = 0, prunes = 0, budget_checks = 0;
    u32 source_references = 1, data_references = 0;
    u32 wakes = 0;
    i64 wake_result = 0;
    i64 fail_table_after = -1;
    bool budget_allowed = true, source_valid = true, expire_in_prepare = false;
    bool installed = false, cow = false;
    memory_result allocation_error = memory_result::none;
    memory_result retain_error = memory_result::none;
    memory_result prepare_error = memory_result::none;
    memory_result install_error = memory_result::none;
    std::string trace;
} fixture;
}

namespace clock { u64 monotonic_ns() { return fixture.now; } }
namespace platform {
bool debug_write(const char* value) { fixture.trace += value; return true; }
}
memory_stats memory_status() { memory_stats value{}; value.free_pages = fixture.free_pages; return value; }
void* physical_pointer(u64 physical) {
    assert(physical == source_frame || physical == data_frame);
    return physical == source_frame ? source_bytes : data_bytes;
}
memory_result allocate_user_page(u64* physical) {
    ++fixture.allocations;
    if (fixture.allocation_error != memory_result::none) return fixture.allocation_error;
    if (!fixture.free_pages) return memory_result::out_of_memory;
    --fixture.free_pages;
    ++fixture.data_references;
    *physical = data_frame;
    return memory_result::none;
}
memory_result retain_user_page(u64 physical) {
    assert(physical == source_frame);
    ++fixture.retains;
    if (fixture.retain_error != memory_result::none) return fixture.retain_error;
    ++fixture.source_references;
    return memory_result::none;
}
memory_result release_user_page(u64 physical) {
    ++fixture.releases;
    if (physical == source_frame) {
        assert(fixture.source_references == 2);
        --fixture.source_references;
    } else {
        assert(physical == data_frame && fixture.data_references == 1);
        --fixture.data_references;
        ++fixture.free_pages;
    }
    return memory_result::none;
}
bool vm_empty_user_leaf_in(u64, u64, bool) { return !fixture.installed; }
memory_result vm_prepare_page_in(u64, u64, u32* free_pages_on_failure) {
    if (fixture.expire_in_prepare) fixture.now = 200;
    if (fixture.prepare_error != memory_result::none) return fixture.prepare_error;
    for (u32 index = 0; index < fixture.table_pages; ++index) {
        if (!fixture.free_pages || fixture.fail_table_after == static_cast<i64>(index)) {
            if (free_pages_on_failure) *free_pages_on_failure = fixture.free_pages;
            // Production preparation prunes partial tables before returning.
            fixture.free_pages += fixture.held_tables;
            fixture.held_tables = 0;
            return memory_result::out_of_memory;
        }
        --fixture.free_pages;
        ++fixture.held_tables;
    }
    return memory_result::none;
}
void vm_prune_empty_page_tables_in(u64, u64) {
    ++fixture.prunes;
    fixture.free_pages += fixture.held_tables;
    fixture.held_tables = 0;
}
memory_result vm_install_page_in(u64, u64, u64, vm_page_protection) {
    if (fixture.install_error == memory_result::none) fixture.installed = true;
    return fixture.install_error;
}
}

namespace xos::arch {
memory_result cow1_install_shared_page(u64 space, u64 address, u64 physical) {
    fixture.cow = true;
    return vm_install_page_in(space, address, physical, vm_page_protection::read_write);
}
namespace {
constexpr u32 system_thread_capacity = XOS_SYSTEM_THREAD_CAPACITY;
#include "pager_records.inc"
process_record recipient{}, provider{};
process_record* current = &provider;
process_record*& active_process() { return current; }
thread_record fault_thread{};
ipc_v1_call_record ipc_v1_calls[ipc_v1_max_pending_calls]{};
ipc_v1_endpoint_record ipc_v1_endpoints[ipc_v1_max_endpoints_system]{};
vma::map recipient_areas;
bool process_trace_enabled = true;

[[noreturn]] void halt() { std::abort(); }
bool pager_process_live(const process_record* process) { return process == &recipient && !process->closing; }
thread_record* pager_fault_waiter(const ipc_v1_call_record& call, u32 slot) {
    return slot == 0 && call.caller_pid == recipient.pid &&
        call.pager_caller_generation == recipient.image_generation ? &fault_thread : nullptr;
}
bool pager_endpoint_bound_to(const ipc_v1_endpoint_record& endpoint, const process_record& owner) {
    return endpoint.client_pid == owner.pid && endpoint.client_generation == owner.image_generation;
}
bool pager_source_page(u64, u64& physical) { physical = source_frame; return fixture.source_valid; }
i64 pager_grant_source(u64, u32, u64& physical) { physical = source_frame; return 0; }
vma::map& process_areas(process_record* process) { assert(process == &recipient); return recipient_areas; }
bool budget_admit(const process_record& owner, process_budget_vector addition, u64* rejected_domain = nullptr) {
    assert(&owner == &recipient && addition.pages == 1 && !addition.processes && !addition.threads &&
           !addition.ipc_objects && !addition.names && !addition.pipes);
    ++fixture.budget_checks;
    if (!fixture.budget_allowed && rejected_domain) *rejected_domain = fixture.rejected_domain;
    return fixture.budget_allowed;
}
void ready_with(thread_record& thread, i64 result) {
    assert(&thread == &fault_thread);
    ++fixture.wakes;
    fixture.wake_result = result;
    thread.state = thread_state::ready;
}
void ipc_v1_wake_call(u32 slot, i64 result) { assert(slot == 0); ready_with(fault_thread, result); }

#include "pager_pressure.inc"

void reset(bool private_mapping = false) {
    fixture = {};
    recipient = {}; provider = {}; fault_thread = {}; recipient_areas = {};
    for (auto& value : ipc_v1_calls) value = {};
    for (auto& value : ipc_v1_endpoints) value = {};
    process_trace_enabled = true;
    recipient.pid = 11; recipient.image_generation = 7; recipient.cr3 = 3;
    provider.pid = 29; provider.image_generation = 13;
    fault_thread.process = &recipient;
    fault_thread.state = thread_state::blocked;
    fault_thread.wait_kind = thread_wait_kind::file_fault;
    fault_thread.wait_target = fault_address;
    auto& call = ipc_v1_calls[0];
    call.state = ipc_v1_call_state::delivered;
    call.caller_pid = recipient.pid; call.receiver_pid = provider.pid;
    call.pager_caller_generation = recipient.image_generation;
    call.reply_token = fault_token; call.pager_binding = binding; call.deadline_ns = 200;
    auto& endpoint = ipc_v1_endpoints[0];
    endpoint.used = true; endpoint.owner_pid = provider.pid;
    endpoint.binding = binding; endpoint.pager_generation = provider.image_generation;
    endpoint.client_pid = recipient.pid; endpoint.client_generation = recipient.image_generation;
    endpoint.pager_accepts_grant = true;
    assert(!recipient_areas.insert({fault_address, fault_address + page_size, binding, vma::kind::pager,
        static_cast<u8>(private_mapping ? vma::pager_private_protection : 0)}));
    std::memset(source_bytes, 0x5a, sizeof(source_bytes));
    std::memset(data_bytes, 0, sizeof(data_bytes));
}

void expect_rejection(const char* cause, u32 free_pages, u64 domain = 0,
                      pager_reply_kind kind = pager_reply_kind::copy) {
    const u32 owned = recipient.user_pages, reserved = recipient.budget_reserved_pages;
    assert(pager_complete_fault(fault_token, kind, source_frame) == static_cast<i64>(ipc_v1_error::resources));
    const std::string expected = "[pager-pressure] pid=11 generation=7 provider=29 provider_generation=13 cause=" +
        std::string(cause) + " free_pages=" + std::to_string(free_pages) + " domain=" + std::to_string(domain) + "\r\n";
    assert(fixture.trace == expected);
    assert(recipient.user_pages == owned && recipient.budget_reserved_pages == reserved);
    assert(ipc_v1_calls[0].state == ipc_v1_call_state::delivered &&
           ipc_v1_calls[0].reply_token == fault_token && ipc_v1_calls[0].deadline_ns == 200);
    assert(!fixture.installed && !fixture.wakes && !fixture.data_references && fixture.source_references == 1);
    assert(!recipient_areas.find(fault_address).pager_resident && fault_thread.state == thread_state::blocked);
}

void admission_failures() {
    reset();
    recipient.user_pages = process_max_pages - 1; recipient.budget_reserved_pages = 1;
    fixture.budget_allowed = false;
    expect_rejection("process_limit", 9);
    assert(!fixture.budget_checks && !fixture.allocations);
    reset(); fixture.budget_allowed = false;
    expect_rejection("tree_budget", 9, fixture.rejected_domain);
    assert(fixture.budget_checks == 1 && !fixture.allocations);
}

void allocation_failures() {
    reset(); fixture.free_pages = 0;
    expect_rejection("physical_data", 0);
    reset(); fixture.allocation_error = memory_result::out_of_memory;
    expect_rejection("data_allocator", 9);
    reset(); fixture.free_pages = 0; fixture.allocation_error = memory_result::invalid;
    expect_rejection("data_allocator", 0);
    reset(); fixture.free_pages = 0; fixture.retain_error = memory_result::invalid;
    expect_rejection("grant_reference", 0, 0, pager_reply_kind::grant);
    assert(fixture.retains == 1 && !fixture.allocations && !fixture.releases);

    reset(); fixture.free_pages = 3; fixture.table_pages = 3;
    expect_rejection("physical_table", 0);
    assert(fixture.free_pages == 3 && fixture.releases == 1 && fixture.prunes == 1);
    // The same token can retry after resource failure, with no extra charge.
    fixture.trace.clear(); fixture.free_pages = 4;
    assert(!pager_complete_fault(fault_token, pager_reply_kind::copy, source_frame));
    assert(fixture.trace.empty() && fixture.installed && recipient.user_pages == 1 && fixture.wakes == 1);

    reset(); fixture.table_pages = 3; fixture.fail_table_after = 2;
    expect_rejection("table_allocator", 6);
    assert(fixture.free_pages == 9 && fixture.releases == 1 && !fixture.held_tables);
    reset(); fixture.prepare_error = memory_result::invalid;
    expect_rejection("table_state", 8);
    assert(fixture.free_pages == 9 && fixture.releases == 1);
    reset(); fixture.table_pages = 2; fixture.install_error = memory_result::already_mapped;
    expect_rejection("table_state", 6);
    assert(fixture.free_pages == 9 && fixture.releases == 1 && !fixture.held_tables);
}

void silent_paths() {
    reset(); process_trace_enabled = false; fixture.free_pages = 0;
    assert(pager_complete_fault(fault_token, pager_reply_kind::copy, source_frame) == static_cast<i64>(ipc_v1_error::resources));
    assert(fixture.trace.empty() && ipc_v1_calls[0].reply_token == fault_token);
    reset(); fixture.source_valid = false;
    assert(pager_complete_fault(fault_token, pager_reply_kind::copy, source_frame) == static_cast<i64>(ipc_v1_error::address));
    assert(fixture.trace.empty() && !fixture.allocations && ipc_v1_calls[0].reply_token == fault_token);
    reset();
    assert(!pager_complete_fault(fault_token, pager_reply_kind::copy, source_frame));
    assert(fixture.trace.empty() && fixture.installed && recipient.user_pages == 1 && fixture.wakes == 1);
    assert(!fixture.wake_result && ipc_v1_calls[0].state == ipc_v1_call_state::free);
    assert(recipient_areas.find(fault_address).pager_resident == 1 && !std::memcmp(source_bytes, data_bytes, page_size));
    reset(true); fixture.free_pages = 0;
    assert(!pager_complete_fault(fault_token, pager_reply_kind::grant, source_frame));
    assert(fixture.trace.empty() && fixture.cow && fixture.installed && fixture.source_references == 2);
    assert(!fixture.allocations && recipient.user_pages == 1 && fixture.wakes == 1);

    for (const bool table_failure : {false, true}) {
        reset(); fixture.expire_in_prepare = true; fixture.table_pages = 3;
        if (table_failure) fixture.free_pages = 3;
        const u32 before = fixture.free_pages;
        assert(pager_complete_fault(fault_token, pager_reply_kind::copy, source_frame) == static_cast<i64>(ipc_v1_error::stale_token));
        assert(fixture.trace.empty() && fixture.wakes == 1 && fixture.wake_result == static_cast<i64>(ipc_v1_error::timeout));
        assert(ipc_v1_calls[0].state == ipc_v1_call_state::free && !recipient.user_pages && !fixture.installed);
        assert(fixture.free_pages == before && !fixture.data_references && !fixture.held_tables);
    }
}
}
}

int main() {
    using namespace xos::arch;
    admission_failures(); allocation_failures(); silent_paths();
    std::puts("PASS production pager pressure causes, identities, allocation-site samples, reply semantics and rollback");
}
