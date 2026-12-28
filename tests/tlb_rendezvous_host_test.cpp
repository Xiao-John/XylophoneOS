// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include <initializer_list>
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <sys/mman.h>
#include <xos/memory.hpp>
#include "core/io_permission_mailbox.hpp"
#include "core/tlb_rendezvous.hpp"
#include "core/tlb_mailbox.hpp"

xos::u64 host_active_cr3, host_invalidations;
xos::u64 host_shootdown_targets;
xos::u64 host_physical_begin, host_physical_bytes;
xos::u8* host_physical_memory;
xos::u64 host_observe_root, host_observe_address, host_observe_backing;
xos::u32 host_observed_breaks, host_shootdown_calls, host_detached_pt_pages;
xos::u32 host_expected_references = 1;
bool host_shootdown_success = true;
extern "C" {
xos::u8 kernel_start[1];
#if defined(__APPLE__)
xos::u8 data_start[1];
#endif
}
namespace xos::arch {
[[noreturn]] void halt() { std::abort(); }
u32 current_cpu_id() { return 0; }
u32 online_cpu_count() { return 2; }
bool synchronize_tlb(tlb::ticket request, u64 targets, u64 timeout) {
    assert(request.root && request.identity && request.generation && timeout == 10000000);
    host_shootdown_targets = targets;
    ++host_shootdown_calls;
    if (request.root == host_observe_root && host_observe_address) {
        u64 physical = 0;
        page_permissions permissions{};
        // Observe the production page table at the exact remote-ACK boundary.
        // Neither expanded rights nor replacement backing may be visible yet.
        assert(query_page_in(request.root, host_observe_address, &physical, &permissions) ==
               memory_result::not_mapped);
        assert(user_page_references(host_observe_backing) == host_expected_references);
        assert(*static_cast<u64*>(physical_pointer(host_observe_backing)) == 0x89abcdef);
        if (host_detached_pt_pages) {
            // The parent is detached, but its PT is still allocated until ACK.
            assert(vm_empty_user_leaf_in(request.root, host_observe_address, false));
            assert(!vm_empty_user_leaf_in(request.root, host_observe_address, true));
            assert(memory_status().allocated_pages == host_detached_pt_pages);
        }
        ++host_observed_breaks;
    }
    return host_shootdown_success;
}
}
namespace xos {
// Test-only adapters into the real paging registry, emitted beside paging.cpp.
tlb::result host_cpu_add(u32, u64);
tlb::result host_cpu_switch(u32, u64, u64, bool);
tlb::result host_retire(u64, u64, u64, tlb::snapshot&);
tlb::result host_ack(tlb::ticket, u32, u64);
tlb::result host_offline(u32, u64);
}

static void last_leaf_removal(xos::u64 root) {
    using namespace xos;
    // The mapping at 0x40000000 keeps this PD alive in a different PT.
    constexpr u64 address = 0x52000000, sibling = address + 511 * page_size;
    const auto baseline = memory_status().allocated_pages;
    u64 data = 0, neighbor = 0, removed = 0, observed = 0;
    vm_page_protection protection{};
    assert(allocate_user_page(&data) == memory_result::none);
    assert(allocate_user_page(&neighbor) == memory_result::none);
    assert(vm_prepare_page_in(root, address) == memory_result::none);
    assert(vm_install_page_in(root, address, data, vm_page_protection::read_write) == memory_result::none);
    *static_cast<u64*>(physical_pointer(data)) = 0x89abcdef;
    constexpr vm_page_protection modes[] = {vm_page_protection::read, vm_page_protection::none};
    for (auto mode : modes) {
        assert(vm_install_page_in(root, sibling, neighbor, mode) == memory_result::none);
        const auto calls = host_shootdown_calls;
        assert(vm_remove_page_in(root, address, &removed) == memory_result::none && removed == data);
        assert(host_shootdown_calls == calls + 1 && vm_empty_user_leaf_in(root, address, true));
        assert(vm_lookup_page_in(root, sibling, &observed, &protection) == memory_result::none);
        assert(observed == neighbor && protection == mode && user_page_references(neighbor) == 1);
        assert(memory_status().allocated_pages == baseline + 3);
        assert(vm_install_page_in(root, address, data, vm_page_protection::read_write) == memory_result::none);
        assert(vm_remove_page_in(root, sibling, &removed) == memory_result::none && removed == neighbor);
    }
    assert(release_user_page(neighbor) == memory_result::none);

    host_observe_root = root;
    host_observe_address = address;
    host_observe_backing = data;
    host_detached_pt_pages = baseline + 2;
    const auto calls = host_shootdown_calls;
    removed = 0xdeadbeef;
    host_shootdown_success = false;
    assert(vm_remove_page_in(root, address, &removed) == memory_result::out_of_memory);
    assert(host_shootdown_calls == calls + 1 && host_shootdown_targets == 2 && removed == 0xdeadbeef);
    assert(vm_lookup_page_in(root, address, &observed, &protection) == memory_result::none);
    assert(observed == data && protection == vm_page_protection::read_write);
    assert(memory_status().allocated_pages == baseline + 2 && user_page_references(data) == 1);
    host_shootdown_success = true;
    assert(vm_remove_page_in(root, address, &removed) == memory_result::none && removed == data);
    assert(host_shootdown_calls == calls + 2 && host_shootdown_targets == 2);
    assert(memory_status().allocated_pages == baseline + 1 && user_page_references(data) == 1);
    assert(release_user_page(removed) == memory_result::none);
    assert(memory_status().allocated_pages == baseline);
    host_observe_address = host_detached_pt_pages = 0;
    std::puts("PASS last-leaf PT detach uses one flush, rolls back on timeout and preserves visible/hidden siblings");
}

static void shared_page_protection(xos::u64 target) {
    using namespace xos;
    using mode = vm_page_protection;
    using status = memory_result;
    constexpr u64 backing = 0x100000000000ull, view = 0x52000000, sibling = view + page_size;
    const auto baseline = memory_status().allocated_pages;
    const auto users = user_pages_status();
    const u64 source = arch::create_address_space();
    u64 shared = 0, other = 0, physical = 0, removed = 0;
    page_permissions rights{};
    assert(source && allocate_user_page(&shared) == status::none);
    *static_cast<u64*>(physical_pointer(shared)) = 0x89abcdef;
    assert(vm_prepare_page_in(source, backing) == status::none);
    assert(vm_install_page_in(source, backing, shared, mode::read_write) == status::none);
    const auto before = memory_status().allocated_pages;
    memory_self_test_fail_after(0);
    assert(vm_prepare_page_in(target, view) == status::out_of_memory);
    assert(memory_status().allocated_pages == before && user_page_references(shared) == 1);
    memory_self_test_fail_after(-1);
    assert(vm_prepare_page_in(target, view) == status::none);
    assert(retain_user_page(shared) == status::none);
    assert(vm_install_page_in(target, view, shared, mode::read) == status::none);
    assert(vm_protect_shared_page_in(target, view, mode::read_execute) == status::invalid);
    assert(vm_protect_shared_page_in(target, view + 1, mode::read_write) == status::invalid);
    assert(vm_protect_shared_page_in(target, sibling, mode::read) == status::not_mapped);

    // A multiply referenced private page still requires COW and a fresh frame.
    assert(allocate_user_page(&other) == status::none && retain_user_page(other) == status::none);
    assert(vm_install_page_in(target, sibling, other, mode::read) == status::none);
    assert(vm_protect_page_in(target, sibling, mode::read_write) == status::none);
    assert(query_page_in(target, sibling, &physical, &rights) == status::none);
    assert(physical == other && !rights.writable && !rights.executable);
    user_write_page copy{};
    assert(inspect_user_write_in(target, sibling, copy) == status::none && copy.mapping);
    assert(vm_protect_shared_page_in(target, sibling, mode::read_write) == status::invalid);
    memory_self_test_fail_after(0);
    assert(stage_user_write(copy) == status::out_of_memory && !copy.replacement);
    assert(user_write_unchanged_in(target, copy) && user_page_references(other) == 2);

    // A shared transition must succeed even when no spare frame can be allocated.
    const auto pages = memory_status().allocated_pages;
    host_observe_root = target;
    host_observe_address = view;
    host_observe_backing = shared;
    host_expected_references = 2;
    const auto breaks = host_observed_breaks;
    const auto verify = [&](mode expected) {
        mode actual{};
        assert(vm_lookup_page_in(target, view, &physical, &actual) == status::none);
        assert(physical == shared && actual == expected && user_page_references(shared) == 2);
        assert(memory_status().allocated_pages == pages && host_shootdown_targets == 2);
        if (expected == mode::none) {
            assert(query_page_in(target, view, &physical, &rights) == status::not_mapped);
        } else {
            assert(query_page_in(target, view, &physical, &rights) == status::none);
            assert(physical == shared && rights.user && !rights.executable);
            assert(rights.writable == (expected == mode::read_write));
        }
    };
    mode prior = mode::read;
    constexpr mode modes[] = {mode::read_write, mode::read, mode::none, mode::read_write};
    for (const auto next : modes) {
        host_shootdown_success = false;
        assert(vm_protect_shared_page_in(target, view, next) == status::out_of_memory);
        verify(prior);
        host_shootdown_success = true;
        assert(vm_protect_shared_page_in(target, view, next) == status::none);
        verify(next);
        prior = next;
    }
    memory_self_test_fail_after(-1);
    assert(host_observed_breaks == breaks + 8 && user_write_unchanged_in(target, copy));
    assert(inspect_user_write_in(target, view, copy) == status::none && !copy.mapping);
    host_observe_address = 0;
    host_expected_references = 1;
    *static_cast<u64*>(physical_pointer(physical)) = 0x12345678;
    assert(query_page_in(source, backing, &physical, &rights) == status::none);
    assert(physical == shared && rights.writable && !rights.executable);
    assert(*static_cast<u64*>(physical_pointer(physical)) == 0x12345678);
    assert(vm_remove_page_in(target, sibling, &removed) == status::none && removed == other);
    assert(release_user_page(other) == status::none && release_user_page(other) == status::none);
    assert(vm_remove_page_in(source, backing, &removed) == status::none && removed == shared);
    assert(release_user_page(removed) == status::none && arch::destroy_address_space(source) == 3);
    host_shootdown_success = false;
    removed = 0xdeadbeef;
    assert(vm_remove_page_in(target, view, &removed) == status::out_of_memory && removed == 0xdeadbeef);
    assert(query_page_in(target, view, &physical, &rights) == status::none && rights.writable);
    assert(physical == shared && user_page_references(shared) == 1);
    assert(*static_cast<u64*>(physical_pointer(physical)) == 0x12345678);
    host_shootdown_success = true;
    assert(vm_remove_page_in(target, view, &removed) == status::none && removed == shared);
    assert(release_user_page(removed) == status::none && memory_status().allocated_pages == baseline);
    assert(user_pages_status().unique_pages == users.unique_pages && user_pages_status().references == users.references);
    std::puts("PASS shared R/NONE/RW preserves NX and frame across ACK failure, private COW and final alias release");
}

int main() {
    using namespace xos;
    using tlb::result;
    constexpr u64 physical_base = 0x10000000;
    constexpr u64 physical_bytes = 160 * 1024 * 1024;
    // Production physical addresses are translated by the test ISA adapter;
    // the host chooses a vacant range, including on native arm64 macOS.
    void* mapping = mmap(nullptr, physical_bytes, PROT_READ | PROT_WRITE,
                         MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    assert(mapping != MAP_FAILED);
    host_physical_memory = static_cast<u8*>(mapping);
    host_physical_begin = physical_base;
    host_physical_bytes = physical_bytes;
    boot_info info{};
    info.reserved_low_end = physical_base;
    info.region_count = 1;
    memory_region region{physical_base, physical_bytes, memory_kind::usable, 0};
    memory_init(info, &region);
    // The host adapter can address the exact physical frames, including
    // an occupied high page which must prevent a whole extent loan.
    constexpr u64 mib = 1ull << 20, top = physical_base + physical_bytes;
    const auto initial = memory_status().free_pages;
    u64 pinned = 0, loan = 0, loan_page = 0;
    assert(allocate_page_in_range(top - page_size, top, &pinned) == memory_result::none);
    assert(lend_free_extent(&loan) == memory_result::none && loan == top - 2 * mib);
    assert(memory_status().free_pages == initial - 257);
    assert(allocate_page_in_range(loan, loan + mib, &loan_page) == memory_result::out_of_memory);
    assert(release_kernel_pages(loan, 256) == memory_result::none);
    assert(allocate_page_in_range(loan, loan + page_size, &loan_page) == memory_result::none && loan_page == loan);
    *static_cast<u64*>(physical_pointer(loan_page)) = 0x1122334455667788ull;
    assert(release_page(loan_page) == memory_result::none);
    assert(lend_free_extent(&loan) == memory_result::none && loan == loan_page);
    assert(release_kernel_pages(loan, 256) == memory_result::none);
    assert(allocate_page_in_range(loan, loan + page_size, &loan_page) == memory_result::none);
    assert(!*static_cast<u64*>(physical_pointer(loan_page)));
    assert(release_page(loan_page) == memory_result::none && release_page(pinned) == memory_result::none);
    assert(memory_status().free_pages == initial);
    // Position the rotating allocation hint at a low free MiB.
    const auto hot = physical_base + 32 * mib;
    u64 user = 0;
    assert(allocate_page_in_range(hot, hot + page_size, &pinned) == memory_result::none);
    assert(release_page(pinned) == memory_result::none);
    assert(allocate_user_page(&user) == memory_result::none);
    assert(user == hot && release_user_page(user) == memory_result::none);
    assert(lend_free_extent(&loan) == memory_result::none && loan == hot);
    assert(release_kernel_pages(loan, 256) == memory_result::none);
    assert(memory_status().free_pages == initial);
    // Reoccupy a hinted segment before the balloon can consume the hint.
    assert(allocate_page_in_range(hot, hot + page_size, &pinned) == memory_result::none);
    assert(release_page(pinned) == memory_result::none);
    assert(allocate_user_page(&user) == memory_result::none && user == hot);
    assert(release_user_page(user) == memory_result::none);
    assert(allocate_page_in_range(hot, hot + page_size, &pinned) == memory_result::none);
    assert(lend_free_extent(&loan) == memory_result::none && loan != hot);
    assert(release_kernel_pages(loan, 256) == memory_result::none && release_page(pinned) == memory_result::none);
    assert(memory_status().free_pages == initial);
    std::puts("PASS recently released user extent selected first and rechecked after reallocation");
    std::puts("PASS free extents skip live pages, exclude allocation and return zeroed frames on reuse");
    u64 pdpt = 0, pd = 0;
    assert(allocate_page(&host_active_cr3) == memory_result::none);
    assert(allocate_page(&pdpt) == memory_result::none);
    assert(allocate_page(&pd) == memory_result::none);
    static_cast<u64*>(physical_pointer(host_active_cr3))[0] = pdpt | 3;
    static_cast<u64*>(physical_pointer(pdpt))[0] = pd | 3;
    const u64 bootstrap = host_active_cr3;
    const u32 baseline = memory_status().allocated_pages;

    const u64 root = arch::create_address_space();
    assert(root);
    u64 page = 0;
    assert(allocate_user_page(&page) == memory_result::none);
    assert(map_page_in(root, 0x40000000, page, {true, false, true}) == memory_result::none);
    *static_cast<u64*>(physical_pointer(page)) = 0x1234;
    assert(arch::activate_address_space(root));
    assert(host_active_cr3 == root && host_invalidations == 1);
    assert(!arch::address_space_reclaim_ready(root, 10, 20));
    assert(arch::activate_address_space(bootstrap) && host_invalidations == 2);
    assert(arch::address_space_reclaim_ready(root, 10, 20));
    assert(!arch::activate_address_space(root) && host_active_cr3 == bootstrap);
    assert(arch::destroy_address_space(root) == 5);
    assert(memory_status().allocated_pages == baseline && !user_pages_status().references);
    std::puts("PASS production CR3 switch, retiring-root admission and reclaim-after-flush");

    const u64 remote = arch::create_address_space();
    assert(remote);
    assert(allocate_user_page(&page) == memory_result::none);
    assert(map_page_in(remote, 0x40000000, page, {true, false, true}) == memory_result::none);
    *static_cast<u64*>(physical_pointer(page)) = 0x5678;
    assert(host_cpu_add(1, 23) == result::complete);
    assert(host_cpu_switch(1, 23, remote, true) == result::complete);
    const auto mapped_pages = memory_status().allocated_pages;
    u64 removed = 0xdeadbeef, observed = 0;
    page_permissions permissions{};
    host_shootdown_success = false;
    assert(unmap_page_in(remote, 0x40000000, &removed) == memory_result::out_of_memory);
    assert(host_shootdown_targets == 2 && removed == 0xdeadbeef);
    assert(query_page_in(remote, 0x40000000, &observed, &permissions) == memory_result::none);
    assert(observed == page && permissions.writable && user_page_references(page) == 1);
    assert(memory_status().allocated_pages == mapped_pages);
    host_shootdown_success = true;

    constexpr u64 vm_address = 0x100000000000ull;
    u64 vm_page = 0;
    assert(allocate_user_page(&vm_page) == memory_result::none);
    assert(vm_prepare_page_in(remote, vm_address) == memory_result::none);
    *static_cast<u64*>(physical_pointer(vm_page)) = 0x89abcdef;
    const auto before_fresh_install = host_shootdown_calls;
    host_shootdown_success = false;
    assert(vm_install_page_in(remote, vm_address, vm_page, vm_page_protection::read_write) == memory_result::none);
    assert(host_shootdown_calls == before_fresh_install); // zero -> present cannot fail an ACK
    host_shootdown_success = true;
    host_observe_root = remote;
    host_observe_address = vm_address;
    host_observe_backing = vm_page;
    const auto vm_pages = memory_status().allocated_pages;
    vm_page_protection protection{};
    assert(vm_detach_page_in(remote, vm_address, &observed) == memory_result::none && observed == vm_page);
    assert(memory_status().allocated_pages == vm_pages && user_page_references(vm_page) == 1);
    assert(vm_lookup_page_in(remote, vm_address, &observed, &protection) == memory_result::not_mapped);
    assert(vm_install_page_in(remote, vm_address, vm_page, vm_page_protection::read_write) == memory_result::none);
    assert(memory_status().allocated_pages == vm_pages); // restore requires no allocation
    host_shootdown_success = false;
    assert(vm_protect_page_in(remote, vm_address, vm_page_protection::read) == memory_result::out_of_memory);
    assert(vm_lookup_page_in(remote, vm_address, &observed, &protection) == memory_result::none);
    assert(observed == vm_page && protection == vm_page_protection::read_write);
    assert(vm_remove_page_in(remote, vm_address, &removed) == memory_result::out_of_memory);
    assert(removed == 0xdeadbeef && memory_status().allocated_pages == vm_pages);
    host_shootdown_success = true;
    assert(vm_protect_page_in(remote, vm_address, vm_page_protection::read) == memory_result::none);
    host_shootdown_success = false;
    assert(vm_protect_page_in(remote, vm_address, vm_page_protection::read_write) == memory_result::out_of_memory);
    assert(vm_lookup_page_in(remote, vm_address, &observed, &protection) == memory_result::none);
    assert(observed == vm_page && protection == vm_page_protection::read);
    assert(query_page_in(remote, vm_address, &observed, &permissions) == memory_result::none &&
           !permissions.writable && !permissions.executable);
    assert(memory_status().allocated_pages == vm_pages && user_page_references(vm_page) == 1);
    host_shootdown_success = true;
    assert(vm_protect_page_in(remote, vm_address, vm_page_protection::none) == memory_result::none);
    host_shootdown_success = false;
    assert(vm_protect_page_in(remote, vm_address, vm_page_protection::read_write) == memory_result::out_of_memory);
    assert(vm_lookup_page_in(remote, vm_address, &observed, &protection) == memory_result::none &&
           observed == vm_page && protection == vm_page_protection::none);
    assert(query_page_in(remote, vm_address, &observed, &permissions) == memory_result::not_mapped);
    host_shootdown_success = true;
    assert(vm_protect_page_in(remote, vm_address, vm_page_protection::read_write) == memory_result::none);
    assert(query_page_in(remote, vm_address, &observed, &permissions) == memory_result::none &&
           observed == vm_page && permissions.writable && !permissions.executable);
    assert(host_observed_breaks == 8);
    assert(vm_remove_page_in(remote, vm_address, &removed) == memory_result::none && removed == vm_page);
    host_observe_address = 0;
    assert(release_user_page(removed) == memory_result::none);
    assert(memory_status().allocated_pages == mapped_pages);
    std::puts("PASS production unmap/protect timeout preserves PTE, output, backing and page tables; ACK retry reclaims");
    std::puts("PASS break-before-make exposes no new rights before ACK; failed R/NONE to RW restores old rights; fresh install needs no ACK");
    last_leaf_removal(remote);
    shared_page_protection(remote);
    tlb::snapshot first{};
    assert(host_retire(remote, 100, 110, first) == result::pending && first.targets == 2);
    assert(host_ack(first.request, 1, 23) == result::invalid); // CPU still uses it.
    const auto held = memory_status().allocated_pages;
    tlb::snapshot expired{};
    assert(host_retire(remote, 110, 1000, expired) == result::timed_out);
    assert(expired.deadline == 110 && expired.state == tlb::phase::quarantined);
    assert(!arch::address_space_reclaim_ready(remote, 111, 1000));
    assert(memory_status().allocated_pages == held && user_page_references(page) == 1);
    assert(*static_cast<u64*>(physical_pointer(page)) == 0x5678);
    assert(!arch::activate_address_space(remote));
    auto stale = first.request;
    ++stale.generation;
    assert(host_ack(stale, 1, 23) == result::invalid);
    assert(host_cpu_switch(1, 23, 0, false) == result::pending);
    assert(!arch::address_space_reclaim_ready(remote, 112, 1000));
    assert(host_cpu_switch(1, 23, 0, true) == result::complete);
    assert(arch::address_space_reclaim_ready(remote, 113, 1000));
    assert(arch::destroy_address_space(remote) == 5);
    assert(memory_status().allocated_pages == baseline && !user_pages_status().references);
    std::puts("PASS pending/timeout preserves real page tables and backing; failed flush cannot ACK; late flush reconciles");

    const u64 reused = arch::create_address_space();
    assert(reused == remote); // allocator deliberately reuses the physical root.
    assert(host_cpu_switch(1, 23, reused, true) == result::complete);
    tlb::snapshot newer{};
    assert(host_retire(reused, 120, 130, newer) == result::pending);
    assert(newer.request.identity != first.request.identity);
    assert(host_ack(first.request, 1, 23) == result::invalid);
    assert(host_offline(1, 22) == result::invalid);
    assert(!arch::address_space_reclaim_ready(reused, 130, 1000));
    assert(host_offline(1, 23) == result::complete);
    assert(host_cpu_add(1, 24) == result::invalid);
    assert(host_ack(newer.request, 1, 23) == result::invalid);
    assert(arch::address_space_reclaim_ready(reused, 131, 1000));
    assert(arch::destroy_address_space(reused) == 3);
    assert(memory_status().allocated_pages == baseline);
    std::puts("PASS root reuse rejects old identity/ACK; only matching platform offline proof retires target");

    tlb::registry<1> bounded;
    assert(bounded.create(4096) == result::complete);
    assert(bounded.create(8192) == result::exhausted);
    tlb::snapshot item{};
    assert(bounded.begin(4096, 20, 19, item) == result::timed_out);
    assert(bounded.begin(4096, 20, 20, item) == result::complete);
    assert(bounded.claim(item.request) == result::complete);
    assert(bounded.claim(item.request) == result::invalid);
    assert(bounded.finish(item.request) == result::complete);
    assert(bounded.finish(item.request) == result::invalid);
    assert(bounded.create(4096) == result::complete);
    assert(bounded.acknowledge(item.request, 0, 1) == result::invalid);
    std::puts("PASS bounded admission, expired start, exactly-once reclaim and stale retired generation");

    tlb::mailboxes<2> inbox;
    const tlb::ticket old_request{4096, 1, 3}, new_request{4096, 2, 1};
    assert(!inbox.publish(2, old_request) && !inbox.publish(0, {}));
    const u64 old_sequence = inbox.publish(1, old_request);
    assert(old_sequence && !inbox.complete(1, old_sequence));
    assert(!inbox.consume(1, [](tlb::ticket) { return false; }));
    assert(!inbox.complete(1, old_sequence));
    u64 new_sequence = 0;
    assert(!inbox.consume(1, [&](tlb::ticket request) {
        assert(request.root == old_request.root && request.identity == 1 && request.generation == 3);
        new_sequence = inbox.publish(1, new_request); // timeout/reuse while old flush is in flight
        return true;
    }));
    assert(new_sequence && new_sequence != old_sequence);
    assert(!inbox.complete(1, old_sequence) && !inbox.complete(1, new_sequence));
    assert(inbox.consume(1, [&](tlb::ticket request) {
        assert(request.root == new_request.root && request.identity == 2 && request.generation == 1);
        return true;
    }));
    assert(inbox.complete(1, new_sequence) && !inbox.complete(1, old_sequence));
    assert(!inbox.consume(1, [](tlb::ticket) { std::abort(); return false; }));
    std::puts("PASS production mailbox failed flush, superseded request, reused root and late ACK identity");

    const auto no_clock = []() -> bool { std::abort(); };
    const auto no_relax = [] { std::abort(); };
    const auto flush = [](tlb::ticket) { return true; };
    u64 sequences[2]{0, new_sequence};
    u64 missing = ~u64{0};
    assert(inbox.wait(sequences, no_clock, no_relax, &missing) && !missing); // Already acknowledged.

    // The initial scan misses the ACK. The peer flushes while the initiator
    // samples the clock, so the deadline check must re-read this exact ticket.
    sequences[1] = inbox.publish(1, {4096, 2, 2});
    u32 samples = 0;
    assert(inbox.wait(sequences, [&] {
        ++samples;
        assert(!inbox.complete(1, sequences[1]));
        assert(inbox.consume(1, flush));
        return true;
    }, no_relax, &missing));
    assert(samples == 1 && !missing && inbox.complete(1, sequences[1]));

    const auto deadline = [&] { ++samples; return true; };
    sequences[1] = inbox.publish(1, {4096, 2, 3});
    assert(!inbox.wait(sequences, deadline, no_relax));
    assert(samples == 2 && !inbox.complete(1, sequences[1]));
    const u64 late_sequence = sequences[1];
    assert(inbox.consume(1, flush));
    sequences[1] = inbox.publish(1, {4096, 2, 4});
    assert(inbox.complete(1, late_sequence) && !inbox.complete(1, sequences[1]));
    assert(!inbox.wait(sequences, deadline, no_relax)); // Late ACK belongs to generation 3.

    sequences[0] = inbox.publish(0, {4096, 2, 4});
    assert(!inbox.wait(sequences, [&] {
        assert(inbox.consume(0, flush));
        return true;
    }, no_relax, &missing));
    assert(missing == 2 && inbox.complete(0, sequences[0]) && !inbox.complete(1, sequences[1]));
    u32 polls = 0, pauses = 0;
    assert(inbox.wait(sequences, [&] { return ++polls > 1; }, [&] {
        ++pauses;
        assert(inbox.consume(1, flush));
    }, &missing));
    assert(!missing && polls == 1 && pauses == 1 && inbox.complete(1, sequences[1]));
    std::puts("PASS TLB wait rechecks ACK at deadline, rejects stale or partial ACKs and resumes after relax");

    io_permissions::mailboxes<2> io_inbox;
    const io_permissions::snapshot com1_and_speaker{0x3f8, 8, true};
    const io_permissions::snapshot com1_only{0x3f8, 8, false};
    const io_permissions::snapshot speaker_only{0, 0, true};
    assert(!io_inbox.publish(2, 2, com1_and_speaker));
    assert(!io_inbox.publish(1, 1, com1_and_speaker));
    assert(io_inbox.publish(0, 2, com1_only));
    assert(io_inbox.consume(0, [](io_permissions::snapshot permissions) {
        return permissions.first == 0x3f8 && permissions.length == 8 && !permissions.pc_speaker;
    }));
    assert(io_inbox.complete(0, 2));
    assert(io_inbox.publish(1, 2, com1_and_speaker));
    u64 replacement_generation = 0;
    assert(!io_inbox.consume(1, [&](io_permissions::snapshot permissions) {
        assert(permissions.first == 0x3f8 && permissions.length == 8 && permissions.pc_speaker);
        replacement_generation = 4;
        assert(io_inbox.publish(1, replacement_generation, speaker_only));
        return true;
    }));
    assert(!io_inbox.complete(1, 2) && !io_inbox.complete(1, replacement_generation));
    assert(!io_inbox.consume(1, [](io_permissions::snapshot) { return false; }));
    assert(!io_inbox.complete(1, replacement_generation));
    assert(io_inbox.consume(1, [](io_permissions::snapshot permissions) {
        return permissions.first == 0 && permissions.length == 0 && permissions.pc_speaker;
    }));
    assert(io_inbox.complete(1, replacement_generation) && !io_inbox.complete(1, 2));
    std::puts("PASS I/O bitmap mailbox preserves remaining grants and rejects stale acknowledgements");

    tlb::registry<1, 16> shared;
    assert(shared.create(4096) == result::complete);
    for (u32 cpu : {1u, 15u}) {
        assert(shared.add_cpu(cpu, 9) == result::complete);
        assert(shared.switch_space(cpu, 9, 4096, []() { return true; }) == result::complete);
    }
    tlb::ticket exclusive{};
    assert(shared.begin_local(4096, 0, exclusive) == result::pending);
    assert(shared.begin_local(4096, 0, exclusive, [](u64) { return false; }) == result::pending);
    assert(shared.begin_local(4096, 0, exclusive, [](u64 targets) { return targets == 0x8002; }) == result::complete);
    assert(shared.switch_space(15, 9, 4096, []() { std::abort(); return true; }) == result::pending);
    assert(shared.end_local(exclusive, 0) == result::complete);
    assert(shared.switch_space(15, 9, 4096, []() { return true; }) == result::complete);
    std::puts("PASS multi-resident lease requires every remote CPU to park before publication");

    tlb::registry<1> leases;
    assert(leases.add_cpu(1, 9) == result::complete);
    assert(leases.create(4096) == result::complete);
    tlb::ticket outer{}, nested{}, later{};
    assert(leases.begin_local(4096, 0, outer) == result::complete);
    assert(leases.begin_local(4096, 0, nested) == result::complete && nested.generation == outer.generation);
    assert(leases.switch_space(1, 9, 4096, []() { std::abort(); return true; }) == result::pending);
    assert(leases.may_mutate(4096, 1) == result::pending);
    assert(leases.invalidate(4096, item, 1) == result::pending);
    assert(leases.invalidate(4096, item, 0) == result::complete && item.request.generation == outer.generation);
    assert(leases.begin(4096, 1, 2, item) == result::pending && item.state == tlb::phase::live);
    assert(leases.end_local(outer, 0) == result::complete);
    assert(leases.begin_local(4096, 1, later) == result::pending);
    assert(leases.end_local(nested, 0) == result::complete);
    assert(leases.begin_local(4096, 0, later) == result::complete && later.generation > outer.generation);
    assert(leases.end_local(outer, 0) == result::invalid);
    assert(leases.offline(0, 1) == result::complete);
    assert(leases.begin(4096, 3, 4, item) == result::complete);
    assert(leases.end_local(later, 0) == result::complete); // independent offline proof cancelled it
    assert(leases.claim(item.request) == result::complete && leases.finish(item.request) == result::complete);
    assert(leases.create(4096) == result::complete);
    assert(leases.end_local(later, 0) == result::invalid);
    std::puts("PASS nested local lease, blocked foreign entry/mutation/reclaim, stale generation and proof-bound offline cancellation");
    assert(munmap(mapping, physical_bytes) == 0);
}
