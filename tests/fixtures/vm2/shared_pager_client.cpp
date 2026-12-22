// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include "shared_pager_fixture.hpp"

namespace {
using namespace shared_pager_fixture;

u64 authorize(const route& path, u64 provider, u64 source, u64 foreign, ipc_channel& channel) {
    expect(sdk::ipc_name_connect(path.name, channel), 0, "shared_connect_provider");
    u64 peer = 0;
    expect(sdk::ipc_endpoint_peer(channel.receive, peer), 0, "shared_authenticate_provider");
    need(peer == provider, "shared_provider_pid");
    u64 permission = 0;
    expect(ipc_v1::delegation_authorize(peer, ipc_v1_object_kind::endpoint, call_right,
        permission, source, badge), 0, "shared_authorize_endpoint");
    send(channel, cookie);
    const u64 alias = receive(channel);
    u64 confirmed = 0;
    expect(ipc_v1::delegation_finish(permission, confirmed), 0, "shared_confirm_delegation");
    need(alias && alias == confirmed, "shared_endpoint_alias");
    if (foreign) {
        send(channel, foreign);
        need(receive(channel) == 1, "foreign_grant_authorization_ready");
        u64 alias_out = 0;
        expect(ipc_v1::grant_delegate(foreign, peer, read_grant, alias_out), 0, "foreign_grant_delegate");
        need(alias_out == foreign, "foreign_grant_alias");
    }
    send(channel, badge);
    return alias;
}

struct usage { u64 owned; vm_capacity_info capacity; };

usage sample() {
    usage measured{};
    thread_stats threads{};
    expect(sdk::vm_capacity(measured.capacity), 0, "shared_vm_capacity");
    expect(sdk::syscall(sys_thread_stats, reinterpret_cast<u64>(&threads)), 0, "shared_thread_stats");
    measured.owned = threads.process_user_pages;
    return measured;
}

void check_usage(const usage& baseline, bool mapped, u64 pages) {
    const auto observed = sample();
    need(observed.owned == baseline.owned + pages &&
         observed.capacity.other_used == baseline.capacity.other_used + static_cast<u32>(mapped) &&
         observed.capacity.other_reserved_bytes == baseline.capacity.other_reserved_bytes + (mapped ? mapping_bytes : 0) &&
         observed.capacity.other_committed_bytes == baseline.capacity.other_committed_bytes + pages * page_bytes,
         "shared_exact_consumer_residency");
}

void read_tail(u64 virtual_address) {
    const auto* data = reinterpret_cast<const volatile u8*>(virtual_address + final_page * page_bytes);
    for (u64 byte = 0; byte < page_bytes; ++byte) {
        const u8 expected = byte < tail_bytes ? expected_byte(final_page * page_bytes + byte) : 0;
        if (data[byte] != expected) fail("shared_tail_bytes", static_cast<i64>(byte));
    }
}

void check_budget(u64 expected) {
    process_budget_snapshot snapshot{};
    expect(sdk::query_process_budget(sdk::pid(), snapshot), 0, "shared_query_page_budget");
    need(snapshot.usage.pages == expected && snapshot.attributed.pages == expected &&
         snapshot.limits.pages == expected && (snapshot.flags & process_budget_active),
         "shared_leaf_consumes_logical_quota");
    receipt("F22_SHARED_QUOTA_USED", snapshot.usage.pages, snapshot.limits.pages);
}
}

extern "C" int xos_user_main(const xos::startup_info* startup) {
    using namespace shared_pager_fixture;
    expect(startup->argc, 6, "shared_client_arguments");
    const auto argv = reinterpret_cast<const char* const*>(startup->argv);
    const scenario test = mode(argv[1]);
    const bool first = sdk::equal(argv[2], "a");
    need(first || sdk::equal(argv[2], "b"), "shared_client_role");
    const auto& path = routes[first ? 0 : 1];
    const char* const prefix = argv[5];
    const u64 foreign = (test == scenario::shared || test == scenario::legacy) && !first
        ? make_grant(0, page_bytes, read_grant | manage_grant | delegate_grant) : 0;
    ipc_channel control{};
    const u64 endpoint = authorize(path, parse(argv[3]), parse(argv[4]), foreign, control);
    // Allocate the leaf page table before the global sharing observation.
    const u64 table_anchor = path.begin + 8 * page_bytes;
    expect(sdk::vm_reserve(table_anchor, page_bytes, page_bytes, true), static_cast<i64>(table_anchor),
           "shared_reserve_table_anchor");
    expect(sdk::vm_change(vm_operation::commit, table_anchor, page_bytes, vm_protection::read_write), 0,
           "shared_commit_table_anchor");
    const auto baseline = sample();
    const bool limited = test == scenario::quota && first;
    if (limited) {
        process_budget_snapshot initial{};
        expect(sdk::query_process_budget(sdk::pid(), initial), 0, "shared_read_initial_budget");
        auto limits = initial.attributed;
        need(!initial.domain_id && limits.pages == baseline.owned, "shared_logical_budget_baseline");
        ++limits.pages;
        expect(sdk::set_process_budget(sdk::pid(), limits),
               0, "shared_install_small_consumer_budget");
    }
    const i64 result = test == scenario::legacy
        ? sdk::vm_map_pager(path.begin, mapping_bytes, endpoint, cookie, long_timeout)
        : sdk::vm_map_pager_shared(path.begin, mapping_bytes, endpoint, cookie, long_timeout);
    expect(result, static_cast<i64>(path.begin), "shared_map_selected_protocol");
    check_usage(baseline, true, 0);
    file::client files;
    need(files.init(), "shared_client_files");
    receipt(path.mapped, sdk::pid(), 0);
    need(receive(control) == 1, "shared_warm_order");
    read_tail(path.begin);
    check_usage(baseline, true, 1);
    if (limited) check_budget(baseline.owned + 1);
    receipt(path.warm, sdk::pid(), 1);
    send(control, 2);
    need(receive(control) == 3, "shared_pair_warm");
    send(control, 4);
    wait_gate(files, prefix, path.action_gate);
    read_tail(path.begin);
    check_usage(baseline, true, 1);
    receipt(path.survived, sdk::pid(), 1);

    const u64 warm = path.begin + final_page * page_bytes;
    if (test == scenario::permissions) {
        if (first) *reinterpret_cast<volatile u8*>(warm) = 0;
        else reinterpret_cast<void (*)()>(warm)();
        fail("shared_r_or_nx_violation");
    }
    if ((test == scenario::loss || test == scenario::quota) && first) {
        (void)*reinterpret_cast<const volatile u8*>(path.begin);
        fail("shared_cold_fault_unexpectedly_resumed");
    }

    expect(sdk::vm_unmap_pager(path.begin, mapping_bytes), 0, "shared_unmap_whole_region");
    check_usage(baseline, false, 0);
    receipt(path.unmapped, sdk::pid(), 0);
    wait_gate(files, prefix, 'z');
    if (foreign) expect(ipc_v1::grant_close(foreign), 0, "shared_close_original_foreign_grant");
    expect(sdk::vm_change(vm_operation::unmap, table_anchor, page_bytes), 0, "shared_release_table_anchor");
    return 0;
}
