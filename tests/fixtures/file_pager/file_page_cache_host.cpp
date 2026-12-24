// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include <cassert>
#include <cstdio>
#include <cstring>
#include <file_page_cache_control.hpp>

namespace {
using namespace xos;
using namespace file_page_cache;
using namespace file_page_cache::detail;
alignas(vm_page_size) u8 scratch[vm_page_size];
alignas(vm_page_size) u8 memory[max_pages][vm_page_size];
bool committed_slots[max_pages]{};
u32 limit = 0, live = 0;
i64 commit_error = 0;

// Failed supply rolls back its temporary data/table allocations. A successful
// supply consumes one data page plus zero to three missing page-table pages.
// Only the syscall boundary is modeled; the cache and answer_fault are extracted.
struct fault_simulation {
    bool active = false, complete = false, force_resources = false, files_closed = false;
    bool expire_after_supply = false, clock_fails_after_supply = false;
    u64 deadline_ns = 200, offset = 0;
    i64 clock_ns = 100, release_time = 0, release_error = 0;
    u32 required_pages = 1, free_pages = 0, bytes = vm_page_size;
    u32 supplies = 0, failures = 0, releases = 0, release_attempts = 0, reads = 0;
    u32 reject_supply_at = 0;
    u8 value = 0x42;
} simulation;
constexpr u64 pager_endpoint = 17, fault_token = 91, fault_cookie = 1;
constexpr u32 files_receive = 11;

i64 vm_result(const vm_request& request) {
    assert(request.version == vm_abi_version && request.size == sizeof(request));
    const auto op = static_cast<vm_operation>(request.operation);
    const u64 address = request.address, bytes = request.length;
    const auto protection = static_cast<vm_protection>(request.protection);
    const u64 base = reinterpret_cast<u64>(memory);
    if (op == vm_operation::reserve) {
        assert(!address && bytes == sizeof(memory) && request.alignment == vm_page_size);
        return static_cast<i64>(base);
    }
    assert(address >= base && address - base < sizeof(memory) && (address - base) % vm_page_size == 0);
    if (op == vm_operation::unmap) {
        assert(address == base && bytes == sizeof(memory));
        if (simulation.active) simulation.free_pages += live;
        for (auto& page : committed_slots) page = false;
        live = 0;
        return 0;
    }
    const u64 index = (address - base) / vm_page_size;
    assert(bytes == vm_page_size);
    if (op == vm_operation::commit) {
        assert(!committed_slots[index] && protection == vm_protection::read_write);
        if (commit_error) return commit_error;
        if (live >= limit || (simulation.active && !simulation.free_pages)) return vm_error_resources;
        if (simulation.active) --simulation.free_pages;
        committed_slots[index] = true;
        ++live;
        return 0;
    }
    assert(op == vm_operation::decommit && committed_slots[index] && protection == vm_protection::none);
    if (simulation.active) {
        ++simulation.release_attempts;
        if (simulation.release_error) return simulation.release_error;
        ++simulation.free_pages;
        ++simulation.releases;
        simulation.clock_ns += simulation.release_time;
    }
    committed_slots[index] = false;
    --live;
    std::memset(memory[index], 0xdd, vm_page_size);
    return 0;
}

i64 pager_result(ipc_v1_action action, u64 address) {
    const auto& header = *reinterpret_cast<const ipc_v1_header*>(address);
    assert(header.version == ipc_v1_version && !header.reserved && !simulation.complete);
    if (action == ipc_v1_action::receive) {
        auto& request = *reinterpret_cast<ipc_v1_receive*>(address);
        assert(header.size == sizeof(request) && request.handle == pager_endpoint &&
               request.deadline_ns == ipc_v1_deadline_poll &&
               request.capacity == sizeof(ipc_v1_page_fault_message));
        auto& incoming = *reinterpret_cast<ipc_v1_page_fault_message*>(request.buffer);
        incoming = {ipc_v1_version, sizeof(incoming), fault_cookie, 0, simulation.deadline_ns};
        request.message_length_out = sizeof(incoming);
        request.label_out = ipc_v1_page_fault_label;
        request.badge_out = pager_badge;
        request.reply_token_out = fault_token;
        return 0;
    }
    assert(action == ipc_v1_action::pager_supply);
    const auto& request = *reinterpret_cast<const ipc_v1_pager_supply*>(address);
    assert(header.size == sizeof(request) && request.token == fault_token &&
           !request.reserved0 && !request.reserved1);
    if (request.disposition) {
        assert(request.disposition == 1 && !request.source);
        ++simulation.failures;
        simulation.complete = true;
        return 0;
    }
    assert(simulation.clock_ns > 0 && static_cast<u64>(simulation.clock_ns) < simulation.deadline_ns);
    ++simulation.supplies;
    const auto* source = reinterpret_cast<const u8*>(request.source);
    if (source != scratch) {
        const u64 base = reinterpret_cast<u64>(memory);
        assert(request.source >= base && request.source - base < sizeof(memory));
        assert(committed_slots[(request.source - base) / vm_page_size]);
    }
    // Decommit poisons a removed cache page, detecting a retry from an evicted hit.
    for (u32 at = 0; at < vm_page_size; ++at)
        assert(source[at] == (at < simulation.bytes ? simulation.value : 0));
    if (simulation.supplies == 1) {
        if (simulation.expire_after_supply) simulation.clock_ns = static_cast<i64>(simulation.deadline_ns);
        if (simulation.clock_fails_after_supply) simulation.clock_ns = -1;
    }
    if (simulation.supplies == simulation.reject_supply_at)
        return static_cast<i64>(ipc_v1_error::denied);
    if (simulation.force_resources || simulation.free_pages < simulation.required_pages)
        return static_cast<i64>(ipc_v1_error::resources);
    simulation.free_pages -= simulation.required_pages;
    simulation.complete = true;
    return 0;
}
}

namespace xos::sdk {
i64 syscall(u64 number, u64 first, u64 second, u64 third) {
    if (number == sys_vm) {
        assert(!second && !third);
        return vm_result(*reinterpret_cast<const vm_request*>(first));
    }
    assert(simulation.active);
    if (number == sys_clock_monotonic) return simulation.clock_ns;
    if (number == sys_ipc_wait) {
        assert(first == files_receive && second == static_cast<u64>(ipc_wait_mode::file_reply_until) &&
               third == static_cast<u64>(simulation.clock_ns));
        return simulation.files_closed ? thread_error_not_found : thread_error_timeout;
    }
    assert(number == sys_ipc_v1 && !third);
    return pager_result(static_cast<ipc_v1_action>(first), second);
}
}

namespace xos::file {
retained_page_source::~retained_page_source() = default;
i64 retained_page_source::read_page(u64 offset, void* output) {
    assert(simulation.active && offset == simulation.offset && client_.deadline() == simulation.deadline_ns);
    ++simulation.reads;
    std::memset(output, simulation.value, vm_page_size);
    return vm_page_size;
}
}

namespace {
#include "resident_cache.inc"

class provider {
public:
#include "provider_fault.inc"
private:
    u32 files_receive_ = files_receive;
    file::client files_{};
    file::retained_page_source pins_[max_ranges] = {
        file::retained_page_source(files_), file::retained_page_source(files_),
        file::retained_page_source(files_), file::retained_page_source(files_)};
};

void add(resident_cache& cache, u32 lease, u64 offset, u8 value) {
    std::memset(scratch, value, sizeof(scratch));
    cache.add(lease, offset, vm_page_size);
}

void expect(resident_cache& cache, u32 lease, u64 offset, u8 value) {
    const auto hit = cache.find(lease, offset, vm_page_size);
    assert(hit < max_pages);
    const auto* page = reinterpret_cast<const u8*>(cache.address(hit));
    assert(page[0] == value && page[vm_page_size - 1] == value);
}

void check_pressure() {
    resident_cache cache;
    add(cache, 0, 0, 0x42);
    assert(!cache.usage.resident_pages && !cache.usage.fills && !cache.usage.evictions);

    limit = 2;
    add(cache, 0, 0, 0x13);
    add(cache, 1, 0, 0x37);
    add(cache, 0, vm_page_size, 0xab);
    assert(cache.find(0, 0, vm_page_size) == max_pages);
    expect(cache, 1, 0, 0x37);
    expect(cache, 0, vm_page_size, 0xab);
    assert(cache.usage.resident_pages == 2 && live == 2 &&
           cache.usage.fills == 3 && cache.usage.evictions == 1);

    commit_error = vm_error_busy;
    add(cache, 0, 2 * vm_page_size, 0xcd);
    assert(cache.find(0, 2 * vm_page_size, vm_page_size) == max_pages);
    expect(cache, 1, 0, 0x37);
    assert(cache.usage.fills == 3 && cache.usage.evictions == 1);
    commit_error = 0;

    cache.retire(0);
    assert(live == 1 && cache.usage.resident_pages == 1);
    assert(cache.find(0, vm_page_size, vm_page_size) == max_pages);
    add(cache, 1, vm_page_size, 0xef);
    expect(cache, 1, vm_page_size, 0xef);
    assert(cache.usage.resident_pages == 2 && cache.usage.fills == 4 && cache.usage.evictions == 1);
}

void check_full() {
    resident_cache cache;
    limit = max_pages;
    for (u32 i = 0; i <= max_pages; ++i) add(cache, 0, i * vm_page_size, static_cast<u8>(i));
    assert(live == max_pages && cache.usage.resident_pages == max_pages);
    assert(cache.usage.fills == max_pages + 1 && cache.usage.evictions == 1);
    assert(cache.find(0, 0, vm_page_size) == max_pages);
    expect(cache, 0, max_pages * vm_page_size, max_pages);
}

void reset_fault() {
    assert(!live);
    simulation = {};
    limit = max_pages;
    commit_error = 0;
}

void fill(resident_cache& cache, u32 pages = max_pages) {
    for (u32 index = 0; index < pages; ++index)
        add(cache, 0, index * vm_page_size, static_cast<u8>(simulation.value + index));
}

void answer(resident_cache& cache, u32 bytes = vm_page_size) {
    simulation.active = true;
    simulation.complete = false;
    simulation.bytes = bytes;
    provider worker;
    const backing item{pager_endpoint, simulation.offset, bytes, 0, 0};
    worker.answer_fault(item, fault_cookie, cache);
    assert(simulation.complete);
}

void check_short_slice() {
    reset_fault();
    resident_cache cache;
    simulation.free_pages = 6;
    answer(cache);
    answer(cache);
    std::memset(scratch, 0xcc, sizeof(scratch));
    answer(cache, 37);
    std::fprintf(stderr, "F22_CACHE full_full_short page_reads=%u\n", simulation.reads);
    assert(simulation.reads == 1 && simulation.supplies == 3 && !simulation.failures);
    assert(cache.usage.hits == 1 && cache.usage.misses == 2 && cache.usage.fills == 2 &&
           cache.usage.resident_pages == 2 && !cache.usage.evictions);
    answer(cache, 37); // Exact match wins even with the longer entry first.
    assert(cache.usage.hits == 2 && cache.usage.misses == 2 && cache.usage.fills == 2);
    expect(cache, 0, 0, simulation.value);
    cache.retire(0);
    assert(!live && !cache.usage.resident_pages);
    simulation.free_pages = 2;
    simulation.value = 0x51;
    answer(cache, 36); // A reused lease slot must read from its new source.
    assert(simulation.reads == 2 && simulation.supplies == 5 && !simulation.failures);
}

void check_slice_boundaries() {
    reset_fault();
    resident_cache cache;
    add(cache, 1, 0, 0x13);
    add(cache, 0, vm_page_size, 0x37);
    simulation.free_pages = 6;
    answer(cache, 37); // Other leases and offsets cannot provide a prefix.
    answer(cache, 38); // A shorter entry cannot provide additional bytes.
    assert(simulation.reads == 2);
    answer(cache, 36); // Even a partial page can supply a shorter prefix.
    assert(simulation.reads == 2 && simulation.supplies == 3 && !simulation.failures);
    simulation.files_closed = true;
    answer(cache, 35);
    assert(simulation.failures == 1 && simulation.supplies == 3 && simulation.reads == 2);
    assert(!cache.usage.hits && cache.usage.misses == 3 && cache.usage.fills == 5);
}

void check_slice_pressure() {
    reset_fault();
    resident_cache cache;
    fill(cache, 1);
    std::memset(scratch, 0xcc, sizeof(scratch));
    answer(cache, 37); // Reclaim the source itself before retrying from scratch.
    assert(!simulation.reads && simulation.supplies == 2 && !simulation.failures);
    assert(simulation.releases == 1 && !live && !cache.usage.resident_pages);
    assert(cache.usage.evictions == 1 && cache.usage.misses == 1 && cache.usage.fills == 1);
}

void check_fault_demand(u32 pages, bool miss = false) {
    reset_fault();
    resident_cache cache;
    fill(cache);
    simulation.required_pages = pages;
    if (miss) simulation.offset = max_pages * vm_page_size;
    answer(cache);
    assert(!simulation.failures && simulation.supplies == pages + 1 && simulation.releases == pages);
    assert(!simulation.free_pages && live == max_pages - pages && cache.usage.resident_pages == live);
    assert(cache.usage.evictions == pages + (miss ? 1 : 0) && cache.usage.fills == max_pages + (miss ? 1 : 0));
    assert(cache.usage.hits == (miss ? 0 : 1) && cache.usage.misses == (miss ? 1 : 0));
    assert(simulation.reads == (miss ? 1 : 0));
    assert(cache.find(0, 0, vm_page_size) == max_pages);
    for (u32 index = pages + (miss ? 1 : 0); index < max_pages; ++index)
        expect(cache, 0, index * vm_page_size, static_cast<u8>(simulation.value + index));
    if (miss) expect(cache, 0, simulation.offset, simulation.value);
}

void check_supply_without_pressure() {
    reset_fault();
    resident_cache cache;
    fill(cache);
    simulation.free_pages = 1;
    answer(cache);
    assert(!simulation.failures && simulation.supplies == 1 && !simulation.release_attempts);
    assert(live == max_pages && !cache.usage.evictions);
}

void check_cache_exhausted() {
    const u32 counts[] = {0, max_pages};
    for (const u32 count : counts) {
        reset_fault();
        resident_cache cache;
        fill(cache, count);
        simulation.force_resources = true; // A quota rejection cannot be repaired by physical reclaim.
        answer(cache);
        assert(simulation.failures == 1 && simulation.supplies == count + 1);
        assert(simulation.releases == count && simulation.release_attempts == count);
        assert(!live && !cache.usage.resident_pages && cache.usage.evictions == count);
    }
}

void check_non_resource_failure() {
    for (u32 rejected = 1; rejected <= 2; ++rejected) {
        reset_fault();
        resident_cache cache;
        fill(cache);
        simulation.required_pages = 4;
        simulation.reject_supply_at = rejected;
        answer(cache);
        assert(simulation.failures == 1 && simulation.supplies == rejected);
        assert(simulation.releases == rejected - 1 && live == max_pages - (rejected - 1));
    }
}

void check_reclaim_failure() {
    const i64 errors[] = {vm_error_busy, vm_error_resources};
    for (const i64 error : errors) {
        reset_fault();
        resident_cache cache;
        fill(cache);
        simulation.release_error = error;
        answer(cache);
        assert(simulation.failures == 1 && simulation.supplies == 1 && simulation.release_attempts == 1);
        assert(!simulation.releases && !simulation.free_pages && live == max_pages);
        assert(cache.usage.resident_pages == max_pages && !cache.usage.evictions);
        expect(cache, 0, 0, simulation.value);
    }
}

void check_fault_deadline() {
    for (u32 scenario = 0; scenario < 3; ++scenario) {
        reset_fault();
        resident_cache cache;
        fill(cache);
        simulation.required_pages = 4;
        simulation.expire_after_supply = scenario == 0;
        simulation.clock_fails_after_supply = scenario == 1;
        if (scenario == 2) simulation.release_time = 50;
        answer(cache);
        const u32 released = scenario == 2 ? 2 : 0;
        assert(simulation.failures == 1 && simulation.supplies == (scenario == 2 ? 2 : 1));
        assert(simulation.releases == released && simulation.release_attempts == released);
        assert(live == max_pages - released && cache.usage.evictions == released);
    }
}
}

int main() {
    check_pressure();
    assert(!live);
    check_full();
    assert(!live);
    std::puts("PASS resident FIFO reuse at a partial commit limit, full capacity, and lease reclamation");
    check_short_slice();
    check_slice_boundaries();
    check_slice_pressure();
    check_supply_without_pressure();
    for (u32 pages = 1; pages <= 4; ++pages) check_fault_demand(pages);
    check_fault_demand(4, true);
    check_cache_exhausted();
    check_non_resource_failure();
    check_reclaim_failure();
    check_fault_deadline();
    assert(!live);
    std::puts("PASS bounded fault reclaim, data/table page demand, evicted-hit bytes, deadlines, and terminal failures");
}
