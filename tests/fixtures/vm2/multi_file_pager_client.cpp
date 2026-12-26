// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include "multi_file_pager_fixture.hpp"

namespace {
using namespace multi_pager_fixture;

u64 authorize(const region& mapping, u64 provider, u64 source_handle) {
    ipc_channel channel{};
    expect(sdk::ipc_name_connect(mapping.service, channel), 0, "connect_region_provider");
    u64 peer = 0;
    expect(sdk::ipc_endpoint_peer(channel.receive, peer), 0, "authenticate_region_provider");
    need(peer == provider, "region_provider_pid");
    u64 permission = 0;
    expect(ipc_v1::delegation_authorize(peer, ipc_v1_object_kind::endpoint, call_right,
        permission, source_handle, badge), 0, "authorize_region");
    send(channel, cookie);
    const u64 alias = receive(channel);
    u64 confirmed = 0;
    expect(ipc_v1::delegation_finish(permission, confirmed), 0, "confirm_region_delegation");
    need(alias && alias == confirmed, "region_alias_matches_receipt");
    send(channel, badge);
    return alias;
}

struct usage {
    u64 owned, fragments, reserved, committed;
};

usage sample() {
    vm_capacity_info capacity{};
    thread_stats threads{};
    expect(sdk::vm_capacity(capacity), 0, "vm_capacity");
    expect(sdk::syscall(sys_thread_stats, reinterpret_cast<u64>(&threads)), 0, "thread_stats");
    return {threads.process_user_pages, capacity.other_used,
            capacity.other_reserved_bytes, capacity.other_committed_bytes};
}

void check_usage(usage before, u64 regions, u64 pages, const char* check) {
    const auto current = sample();
    need(current.owned == before.owned + pages && current.fragments == before.fragments + regions &&
         current.reserved == before.reserved + regions * mapping_bytes &&
         current.committed == before.committed + pages * page_bytes, check);
}

void check_page(const region& mapping, u64 index) {
    const auto* data = reinterpret_cast<const volatile u8*>(mapping.begin + index * page_bytes);
    for (u64 at = 0; at < page_bytes; ++at) {
        const u64 offset = index * page_bytes + at;
        const u8 expected = offset < file_bytes
            ? static_cast<u8>(expected_byte(offset) ^ mapping.seed) : 0;
        if (data[at] != expected) fail("page_from_wrong_region", static_cast<i64>(offset));
    }
}

void release(const region& mapping) {
    expect(sdk::vm_unmap_pager(mapping.begin, mapping_bytes), 0, "unmap_exact_region");
}

void reuse(const region& mapping) {
    expect(sdk::vm_reserve(mapping.begin, mapping_bytes, page_bytes, true),
           static_cast<i64>(mapping.begin), "removed_region_address_is_reusable");
    expect(sdk::vm_change(vm_operation::unmap, mapping.begin, mapping_bytes), 0, "release_test_reservation");
}
}

extern "C" int xos_user_main(const xos::startup_info* startup) {
    using namespace multi_pager_fixture;
    expect(startup->argc, 8, "client_arguments");
    const auto argv = reinterpret_cast<const char* const*>(startup->argv);
    const bool old = sdk::equal(argv[1], "old");
    const bool exact = sdk::equal(argv[1], "exact");
    const bool cold_loss = sdk::equal(argv[1], "cold_loss");
    need(old || exact || cold_loss || sdk::equal(argv[1], "warm_loss"), "client_mode");
    const auto left = authorize(first, parse(argv[2]), parse(argv[3]));
    u64 right = 0;
    // An older kernel rejects the second map. Obtain both aliases before
    // mapping on that baseline so its earlier delegation check is reachable.
    if (old) right = authorize(second, parse(argv[4]), parse(argv[5]));
    const auto before = sample();
    expect(sdk::vm_map_pager(first.begin, mapping_bytes, left, cookie, long_timeout),
           static_cast<i64>(first.begin), "map_first_region");
    check_usage(before, 1, 0, "first_region_reservation");
    if (!old) right = authorize(second, parse(argv[4]), parse(argv[5]));
    const auto mapped = sdk::vm_map_pager(second.begin, mapping_bytes, right, cookie, long_timeout);
    if (old) {
        expect(mapped, vm_error_busy, "old_kernel_rejects_second_map");
        check_usage(before, 1, 0, "old_rejection_keeps_first_mapping");
        expect(ipc_v1::handle_release(right, ipc_v1_object_kind::endpoint), 0, "old_rejection_keeps_delegate");
        release(first);
        check_usage(before, 0, 0, "old_baseline_reclaimed");
        receipt("F22_MULTI_OLD_REJECT", sdk::pid(), 1);
        return 0;
    }
    expect(mapped, static_cast<i64>(second.begin), "map_second_region");
    check_usage(before, 2, 0, "both_regions_map_without_loading");
    expect(sdk::vm_unmap_pager(first.begin, 2 * mapping_bytes), vm_error_unmapped, "cannot_unmap_across_regions");
    expect(sdk::vm_unmap_pager(second.begin + page_bytes, 2 * page_bytes), vm_error_unmapped,
           "cannot_unmap_partial_region");
    check_usage(before, 2, 0, "bad_unmaps_keep_both_regions");
    receipt("F22_MULTI_MAPPED", sdk::pid(), 2);

    file::client files;
    need(files.init(), "client_files");
    gate(files, argv[6]);
    if (exact) {
        check_page(first, 0);
        check_usage(before, 2, 1, "one_page_from_first_region");
        check_page(second, 0);
        check_usage(before, 2, 2, "one_page_per_region");
        release(first);
        check_usage(before, 1, 1, "exact_unmap_preserves_right_region");
        reuse(first);
        check_page(second, 0);
        check_usage(before, 1, 1, "first_address_reuse_preserves_right_page");
        receipt("F22_MULTI_LEFT_RELEASED", sdk::pid(), 1);
        gate(files, argv[7]);
        check_page(second, 2);
        check_usage(before, 1, 2, "right_region_still_faults_after_left_unmap");
        release(second);
        check_usage(before, 0, 0, "both_regions_reclaimed");
        receipt("F22_MULTI_CLIENT_DONE", sdk::pid(), 2);
        return 0;
    }

    check_page(cold_loss ? second : first, 0);
    check_usage(before, 2, 1, "one_page_before_provider_death");
    receipt("F22_MULTI_BEFORE_LOSS", sdk::pid(), 1);
    gate(files, argv[7]);
    check_usage(before, 2, 1, "lost_provider_preserves_vma_accounting");
    if (!cold_loss) check_page(first, 0);
    check_page(second, 0);
    check_page(second, 2);
    const u64 surviving_pages = cold_loss ? 2 : 3;
    check_usage(before, 2, surviving_pages, "independent_provider_remains_live");
    receipt("F22_MULTI_AFTER_LOSS", sdk::pid(), surviving_pages);
    (void)*reinterpret_cast<const volatile u8*>(first.begin + 2 * page_bytes);
    fail("cold_page_found_after_its_provider_died");
}
