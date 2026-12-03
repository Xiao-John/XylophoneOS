// SPDX-License-Identifier: Apache-2.0
#include <cassert>
#include <cstdio>
#include <cstring>
#include <xos/file_page_cache.hpp>
#include <xos/vm_abi.hpp>

namespace {
using namespace xos;
using namespace file_page_cache;
alignas(vm_page_size) u8 scratch[vm_page_size];
alignas(vm_page_size) u8 memory[max_pages][vm_page_size];
bool committed_slots[max_pages]{};
u32 limit = 0, live = 0;
i64 commit_error = 0;
}

namespace xos::sdk {
i64 vm_reserve(u64 address, u64 bytes) {
    assert(!address && bytes == sizeof(memory));
    return reinterpret_cast<i64>(memory);
}
i64 vm_change(vm_operation op, u64 address, u64 bytes, vm_protection protection = vm_protection::none) {
    const u64 base = reinterpret_cast<u64>(memory);
    assert(address >= base && address - base < sizeof(memory) && (address - base) % vm_page_size == 0);
    if (op == vm_operation::unmap) {
        assert(address == base && bytes == sizeof(memory));
        for (auto& page : committed_slots) page = false;
        live = 0;
        return 0;
    }
    const u64 index = (address - base) / vm_page_size;
    assert(bytes == vm_page_size);
    if (op == vm_operation::commit) {
        assert(!committed_slots[index] && protection == vm_protection::read_write);
        if (commit_error) return commit_error;
        if (live >= limit) return vm_error_resources;
        committed_slots[index] = true;
        ++live;
        return 0;
    }
    assert(op == vm_operation::decommit && committed_slots[index] && protection == vm_protection::none);
    committed_slots[index] = false;
    --live;
    return 0;
}
}

namespace {
#include "resident_cache.inc"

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
}

int main() {
    check_pressure();
    assert(!live);
    check_full();
    assert(!live);
    std::puts("PASS resident FIFO reuse at a partial commit limit, full capacity, and lease reclamation");
}
