// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include <xos/memory.hpp>
#include "arch/x86_64/cow1_probe.hpp"
#include "core/user_copyout.hpp"
#include "core/tlb_rendezvous.hpp"
#include <sys/mman.h>
#include <cassert>
#include <cstdlib>
#include <cstdio>

xos::u64 host_active_cr3, host_invalidations;
xos::u32 host_cpu;
extern "C" {
xos::u8 kernel_start[1];
#if defined(__APPLE__)
xos::u8 data_start[1];
#endif
}
namespace xos::arch {
[[noreturn]] void halt() { std::abort(); }
u32 current_cpu_id() { return host_cpu; }
u32 online_cpu_count() { return 2; }
bool synchronize_tlb(tlb::ticket, u64, u64) { return true; }
}
namespace xos {
tlb::result host_cow_cpu_add();
tlb::result host_cow_cpu_switch(u64);
}
namespace {
using namespace xos;
constexpr u64 physical_base = 0x10000000;
constexpr u64 physical_bytes = 32 * 1024 * 1024;
constexpr u64 data_address = 0x100000000000;

u64 make_space() {
    const auto space = arch::create_address_space();
    assert(space != 0);
    return space;
}

u64 add_page(u64 space, u64 address, bool write = true) {
    u64 physical = 0;
    assert(allocate_user_page(&physical) == memory_result::none);
    assert(map_page_in(space, address, physical, {write, false, true}) == memory_result::none);
    *reinterpret_cast<u64*>(physical) = 0x12345678;
    return physical;
}

u64 mapped_page(u64 space, u64 address, bool expected_write) {
    u64 physical = 0;
    page_permissions permissions{};
    assert(query_page_in(space, address, &physical, &permissions) == memory_result::none);
    assert(permissions.user && permissions.writable == expected_write);
    return physical;
}

void snapshot(u64 parent, u64 child, u32 count) {
    u64 cursor = data_address;
    u32 copied = 0;
    while (cursor < (u64{1} << 47))
        assert(arch::cow1_stage_batch(parent, child, 4096, &copied, &cursor, 8, nullptr) == memory_result::none);
    assert(copied == count);
    cursor = data_address;
    while (cursor < (u64{1} << 47))
        assert(arch::cow1_publish_batch(parent, child, &cursor, 8) == memory_result::none);
}

struct lazy_credits {
    u64 begin, end;
    u32 limit = 2;
    u32 pending = 0;
    u32 resident = 0;
    u32 attempts = 0;
    bool writable = true;
};

user_copyout_lazy lazy_policy(lazy_credits& credits) {
    return {&credits,
        [](void* context, u64 address) {
            const auto& state = *static_cast<lazy_credits*>(context);
            return state.writable && address >= state.begin && address < state.end;
        },
        [](void* context) {
            auto& state = *static_cast<lazy_credits*>(context);
            ++state.attempts;
            if (state.pending + state.resident >= state.limit) return false;
            ++state.pending;
            return true;
        },
        [](void* context, u32 count, bool publish) {
            auto& state = *static_cast<lazy_credits*>(context);
            assert(count == state.pending);
            state.pending -= count;
            if (publish) state.resident += count;
        }};
}

void verify_empty(u32 baseline) {
    assert(user_pages_status().unique_pages == 0 && user_pages_status().references == 0);
    assert(memory_status().allocated_pages == baseline);
}
}

int main() {
    using namespace xos;
    void* mapping = mmap(reinterpret_cast<void*>(physical_base), physical_bytes,
                         PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);
    assert(mapping == reinterpret_cast<void*>(physical_base));
    boot_info info{};
    info.reserved_low_end = physical_base;
    info.region_count = 1;
    memory_region region{physical_base, physical_bytes, memory_kind::usable, 0};
    memory_init(info, &region);
    u64 bootstrap_pdpt = 0, bootstrap_pd = 0;
    assert(allocate_page(&host_active_cr3) == memory_result::none);
    assert(allocate_page(&bootstrap_pdpt) == memory_result::none);
    assert(allocate_page(&bootstrap_pd) == memory_result::none);
    reinterpret_cast<u64*>(host_active_cr3)[0] = bootstrap_pdpt | 3;
    reinterpret_cast<u64*>(bootstrap_pdpt)[0] = bootstrap_pd | 3;
    const u64 bootstrap = host_active_cr3;
    const u32 baseline = memory_status().allocated_pages;

    {
        const u64 parent = make_space(), child = make_space();
        const u64 original = add_page(parent, data_address);
        snapshot(parent, child, 1);
        assert(host_cow_cpu_add() == tlb::result::complete);
        assert(host_cow_cpu_switch(parent) == tlb::result::complete);
        const u32 before = memory_status().allocated_pages;
        user_copyout output;
        assert(output.prepare(parent, data_address, data_address) == memory_result::out_of_memory);
        assert(arch::cow1_resolve_page(parent, data_address) == memory_result::out_of_memory);
        assert(output.count == 0 && memory_status().allocated_pages == before);
        assert(mapped_page(parent, data_address, false) == original && user_page_references(original) == 2);
        assert(host_cow_cpu_switch(0) == tlb::result::complete);
        output.reset();
        assert(output.prepare(parent, data_address, data_address) == memory_result::none);
        assert(host_cow_cpu_switch(parent) == tlb::result::pending);
        assert(!arch::address_space_reclaim_ready(parent, 10, 20));
        host_cpu = 1;
        assert(vm_protect_page_in(parent, data_address, vm_page_protection::read) == memory_result::out_of_memory);
        assert(vm_prepare_page_in(parent, data_address + page_size) == memory_result::out_of_memory);
        assert(vm_install_page_in(parent, data_address + page_size, original, vm_page_protection::read) == memory_result::out_of_memory);
        host_cpu = 0;
        assert(output.commit() == memory_result::none);
        assert(mapped_page(parent, data_address, true) != original);
        assert(host_cow_cpu_switch(parent) == tlb::result::complete);
        assert(host_cow_cpu_switch(0) == tlb::result::complete);
        arch::destroy_address_space(parent); arch::destroy_address_space(child);
        verify_empty(baseline);
    }
    std::puts("PASS real copyout/COW admission rejects remote residency before allocation; live lease blocks foreign entry/mutation/reclaim");

    // A later allocation failure must not change an earlier destination page.
    {
        const u64 parent = make_space(), child = make_space();
        const u64 first = add_page(parent, data_address);
        const u64 second = add_page(parent, data_address + page_size);
        snapshot(parent, child, 2);
        user_copyout output;
        const u32 before = memory_status().allocated_pages;
        memory_self_test_fail_after(1);
        assert(output.prepare(parent, data_address, data_address + page_size) == memory_result::out_of_memory);
        memory_self_test_fail_after(-1);
        assert(output.count == 0 && memory_status().allocated_pages == before);
        assert(mapped_page(parent, data_address, false) == first);
        assert(mapped_page(parent, data_address + page_size, false) == second);
        assert(user_page_references(first) == 2 && user_page_references(second) == 2);
        output.reset();
        assert(output.prepare(parent, data_address, data_address + page_size) == memory_result::none);
        assert(mapped_page(parent, data_address, false) == first);
        assert(output.prepare(parent, data_address, data_address) == memory_result::none && output.count == 2);
        assert(output.commit() == memory_result::none);
        const u64 private_first = mapped_page(parent, data_address, true);
        assert(private_first != first && *reinterpret_cast<u64*>(private_first) == 0x12345678);
        *reinterpret_cast<u64*>(private_first) = 0x98765432;
        assert(*reinterpret_cast<u64*>(mapped_page(child, data_address, false)) == 0x12345678);
        arch::destroy_address_space(parent);
        assert(arch::cow1_resolve_page(child, data_address) == memory_result::none);
        assert(mapped_page(child, data_address, true) == first && user_page_references(first) == 1);
        arch::destroy_address_space(child);
        verify_empty(baseline);
    }
    std::puts("PASS copyout allocation rollback, atomic publication, duplicate ranges, parent exit and child sole-owner write");

    // Cross-range validation and stale-token rejection roll back every staged copy.
    {
        const u64 parent = make_space(), child = make_space();
        const u64 original = add_page(parent, data_address);
        add_page(parent, data_address + page_size, false);
        snapshot(parent, child, 2);
        user_copyout output;
        const u32 before = memory_status().allocated_pages;
        assert(output.prepare(parent, data_address, data_address) == memory_result::none);
        assert(output.prepare(parent, data_address + page_size, data_address + page_size) == memory_result::invalid);
        assert(output.count == 0 && memory_status().allocated_pages == before);
        assert(mapped_page(parent, data_address, false) == original);
        output.reset();
        assert(output.prepare(parent, data_address, data_address) == memory_result::none);
        assert(vm_protect_page_in(parent, data_address, vm_page_protection::read) == memory_result::none);
        assert(output.commit() == memory_result::invalid && memory_status().allocated_pages == before);
        arch::destroy_address_space(child);
        arch::destroy_address_space(parent);
        verify_empty(baseline);
    }
    std::puts("PASS cross-range permission rollback and unchanged-mapping commit check");

    // Mixed output crosses into a new page table. A rejected or reset write
    // must return its COW replacement, zero pages, page table and held credits.
    {
        const u64 parent = make_space(), child = make_space();
        constexpr u64 lazy_first = data_address + (u64{1} << 21);
        constexpr u64 lazy_last = lazy_first + page_size;
        constexpr u64 cow_address = lazy_first - page_size;
        constexpr u64 hidden_address = cow_address - page_size;
        const u64 original = add_page(parent, cow_address);
        snapshot(parent, child, 1);
        const u64 hidden = add_page(parent, hidden_address);
        assert(vm_protect_page_in(parent, hidden_address, vm_page_protection::none) == memory_result::none);
        lazy_credits credits{hidden_address, lazy_last + page_size};
        const auto policy = lazy_policy(credits);
        user_copyout output;
        const u32 before = memory_status().allocated_pages;

        // An authorized VMA cannot turn a hidden leaf into an absent page.
        assert(output.prepare(parent, hidden_address, hidden_address, &policy) == memory_result::not_mapped);
        assert(output.count == 0 && credits.attempts == 0 && user_page_references(hidden) == 1);
        output.reset();
        memory_self_test_fail_after(4);
        assert(output.prepare(parent, cow_address, lazy_last + page_size, &policy) == memory_result::not_mapped);
        assert(memory_self_test_remaining() == 4 && credits.attempts == 0 && output.count == 0);

        // Reserve the complete set before doing even the preceding COW allocation.
        output.reset();
        credits.limit = 1;
        assert(output.prepare(parent, cow_address, lazy_last, &policy) == memory_result::out_of_memory);
        assert(memory_self_test_remaining() == 4 && credits.attempts == 2 && credits.pending == 0);
        assert(output.count == 0 && memory_status().allocated_pages == before);
        output.reset();
        credits.limit = 2;

        // Allow the COW copy, first demand-zero page and new intermediate table.
        // Failure allocating the second demand-zero page must prune that table.
        memory_self_test_fail_after(3);
        assert(output.prepare(parent, cow_address, lazy_last, &policy) == memory_result::out_of_memory);
        memory_self_test_fail_after(-1);
        assert(output.count == 0 && credits.pending == 0 && credits.resident == 0);
        assert(vm_empty_user_leaf_in(parent, lazy_first, false));
        assert(!vm_empty_user_leaf_in(parent, lazy_first, true));
        assert(memory_status().allocated_pages == before && user_page_references(original) == 2);
        assert(mapped_page(parent, cow_address, false) == original);

        output.reset();
        assert(output.prepare(parent, cow_address, cow_address) == memory_result::none);
        {
            const auto temporary = lazy_policy(credits);
            assert(output.prepare(parent, lazy_first, lazy_first, &temporary) == memory_result::none);
        }
        assert(credits.pending == 1 && credits.resident == 0 && output.count == 2);
        assert(output.prepare(parent, lazy_first, lazy_last, &policy) == memory_result::none);
        assert(credits.pending == 2 && output.count == 3);
        assert(vm_empty_user_leaf_in(parent, lazy_first, true) && vm_empty_user_leaf_in(parent, lazy_last, true));
        assert(mapped_page(parent, cow_address, false) == original);
        credits.writable = false;
        assert(output.commit() == memory_result::invalid);
        assert(credits.pending == 0 && credits.resident == 0 && memory_status().allocated_pages == before);
        assert(!vm_empty_user_leaf_in(parent, lazy_first, true));

        credits.writable = true;
        output.reset();
        assert(output.prepare(parent, cow_address, lazy_last, &policy) == memory_result::none);
        output.reset();
        assert(credits.pending == 0 && credits.resident == 0 && memory_status().allocated_pages == before);
        assert(output.prepare(parent, cow_address, lazy_last, &policy) == memory_result::none);
        assert(output.commit() == memory_result::none && credits.pending == 0 && credits.resident == 2);
        output.reset();
        assert(credits.resident == 2 && output.count == 0);
        const u64 replacement = mapped_page(parent, cow_address, true);
        assert(replacement != original && *reinterpret_cast<const u64*>(replacement) == 0x12345678);
        assert(mapped_page(child, cow_address, false) == original && user_page_references(original) == 1);
        constexpr u64 lazy_addresses[] = {lazy_first, lazy_last};
        for (u64 address : lazy_addresses) {
            u64 physical = 0;
            page_permissions permissions{};
            assert(query_page_in(parent, address, &physical, &permissions) == memory_result::none);
            assert(permissions.user && permissions.writable && !permissions.executable);
            const auto* bytes = static_cast<const u8*>(physical_pointer(physical));
            for (u32 index = 0; index < page_size; ++index) assert(bytes[index] == 0);
        }
        arch::destroy_address_space(child);
        arch::destroy_address_space(parent);
        verify_empty(baseline);
    }
    std::puts("PASS mixed COW and demand-zero copyout validation, credits, rollback and publication");

    // Logical permissions survive NONE/READ transitions and COW fork rollback.
    {
        const u64 parent = make_space(), child = make_space();
        const u64 original = add_page(parent, data_address);
        snapshot(parent, child, 1);
        assert(vm_protect_page_in(parent, data_address, vm_page_protection::none) == memory_result::none);
        assert(vm_protect_page_in(parent, data_address, vm_page_protection::read_write) == memory_result::none);
        assert(mapped_page(parent, data_address, false) == original);
        assert(arch::cow1_resolve_page(parent, data_address) == memory_result::none);
        assert(mapped_page(parent, data_address, true) != original);
        arch::destroy_address_space(child);
        arch::destroy_address_space(parent);
        verify_empty(baseline);
        const u64 source = make_space(), aborted = make_space();
        const u64 page = add_page(source, data_address);
        i64 retained = 0;
        assert(arch::cow1_stage_page(source, aborted, data_address, &retained) == memory_result::out_of_memory);
        assert(user_page_references(page) == 1 && mapped_page(source, data_address, true) == page);
        arch::destroy_address_space(aborted);
        arch::destroy_address_space(source);
        verify_empty(baseline);
    }
    std::puts("PASS logical protection restore and fork retain failure cleanup");

    // Intentionally shared writable mappings must remain shared.
    {
        const u64 first_space = make_space(), second_space = make_space();
        const u64 shared = add_page(first_space, data_address);
        assert(retain_user_page(shared) == memory_result::none);
        assert(map_page_in(second_space, data_address, shared, {true, false, true}) == memory_result::none);
        user_copyout output;
        assert(output.prepare(first_space, data_address, data_address) == memory_result::none && output.count == 0);
        assert(output.commit() == memory_result::none);
        assert(mapped_page(first_space, data_address, true) == shared && user_page_references(shared) == 2);
        arch::destroy_address_space(first_space);
        arch::destroy_address_space(second_space);
        verify_empty(baseline);
    }
    std::puts("PASS explicit writable sharing remains shared");
    {
        const u64 parent = make_space(), child = make_space(), grandchild = make_space();
        const u64 original = add_page(parent, data_address);
        snapshot(parent, child, 1);
        snapshot(child, grandchild, 1);
        assert(user_page_references(original) == 3);
        assert(arch::cow1_resolve_page(parent, data_address) == memory_result::none);
        *reinterpret_cast<u64*>(mapped_page(parent, data_address, true)) = 1;
        assert(arch::cow1_resolve_page(child, data_address) == memory_result::none);
        *reinterpret_cast<u64*>(mapped_page(child, data_address, true)) = 2;
        assert(arch::cow1_resolve_page(grandchild, data_address) == memory_result::none);
        assert(mapped_page(grandchild, data_address, true) == original);
        assert(*reinterpret_cast<u64*>(original) == 0x12345678);
        assert(user_pages_status().unique_pages == 3 && user_pages_status().references == 3);
        arch::destroy_address_space(child);
        arch::destroy_address_space(parent);
        arch::destroy_address_space(grandchild);
        verify_empty(baseline);
    }
    std::puts("PASS three-generation private writes and exact final reference cleanup");
    {
        const u64 parent = make_space(), child = make_space();
        for (u32 i = 0; i <= user_copyout::capacity; ++i) { add_page(parent, data_address + i * page_size); }
        snapshot(parent, child, user_copyout::capacity + 1);
        const u32 before = memory_status().allocated_pages;
        user_copyout output;
        assert(output.prepare(parent, data_address, data_address + 31 * page_size) == memory_result::none);
        assert(output.prepare(parent, data_address + 32 * page_size,
                              data_address + user_copyout::capacity * page_size) == memory_result::out_of_memory);
        assert(output.count == 0 && memory_status().allocated_pages == before);
        arch::destroy_address_space(parent);
        arch::destroy_address_space(child);
        verify_empty(baseline);
    }
    std::puts("PASS bounded copyout metadata exhaustion rolls back earlier output ranges");
    {
        const u64 parent = make_space(), eager = make_space(), cow = make_space();
        add_page(parent, data_address);
        add_page(parent, data_address + page_size, false);
        add_page(parent, data_address + 2 * page_size);
        assert(vm_protect_page_in(parent, data_address + 2 * page_size, vm_page_protection::none) == memory_result::none);
        u32 copied = 0;
        assert(copy_user_pages_in(parent, eager, 4096, &copied) == memory_result::none && copied == 3);
        assert(user_pages_status().unique_pages == 6 && user_pages_status().references == 6);
        snapshot(parent, cow, 3);
        assert(user_pages_status().unique_pages == 6 && user_pages_status().references == 9);
        assert(*reinterpret_cast<u64*>(mapped_page(eager, data_address, true)) ==
               *reinterpret_cast<u64*>(mapped_page(cow, data_address, false)));
        (void)mapped_page(eager, data_address + page_size, false);
        (void)mapped_page(cow, data_address + page_size, false);
        const u64 controls[] = {eager, cow};
        for (u64 space : controls) {
            u64 physical = 0;
            vm_page_protection protection{};
            assert(vm_lookup_page_in(space, data_address + 2 * page_size, &physical, &protection) == memory_result::none);
            assert(protection == vm_page_protection::none && *reinterpret_cast<u64*>(physical) == 0x12345678);
        }
        arch::destroy_address_space(parent);
        arch::destroy_address_space(eager);
        arch::destroy_address_space(cow);
        verify_empty(baseline);
    }
    std::puts("PASS eager/COW real page backend equivalence: RW/R/NONE; eager adds 3 unique data pages, COW adds 0");
    host_active_cr3 = bootstrap;
    assert(munmap(mapping, physical_bytes) == 0);
}
