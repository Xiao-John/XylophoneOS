// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include "file_pager_fixture.hpp"

namespace {
using namespace pager_fixture;

u64 accept_pager(u64 expected_peer, u64 source_handle) {
    ipc_channel channel{};
    expect(sdk::ipc_name_connect(control_name, channel), 0, "connect_pager_control");
    u64 actual_peer = 0;
    expect(sdk::ipc_endpoint_peer(channel.receive, actual_peer), 0, "authenticate_pager");
    need(actual_peer == expected_peer, "pager_pid");
    u64 permission = 0;
    expect(ipc_v1::delegation_authorize(actual_peer, ipc_v1_object_kind::endpoint, call_right,
        permission, source_handle, badge), 0, "authorize_pager_call_only");
    send(channel, cookie);
    const u64 alias = receive(channel);
    u64 confirmed = 0;
    expect(ipc_v1::delegation_finish(permission, confirmed), 0, "complete_pager_consent");
    need(alias != 0 && alias == confirmed, "confirm_pager_alias");
    send(channel, badge);
    return alias;
}

u32 owned_pages() {
    thread_stats stats{};
    expect(sdk::syscall(sys_thread_stats, reinterpret_cast<u64>(&stats)), 0, "thread_stats");
    need(stats.header.version == thread_abi_version && stats.header.size == sizeof(stats), "thread_stats_version");
    return stats.process_user_pages;
}

vm_capacity_info vm_usage() {
    vm_capacity_info usage{};
    expect(sdk::vm_capacity(usage), 0, "vm_capacity");
    return usage;
}

void expect_pager_usage(const vm_capacity_info& before, bool mapped, u64 pages) {
    const auto after = vm_usage();
    need(after.other_used == before.other_used + (mapped ? 1u : 0u) &&
         after.other_reserved_bytes == before.other_reserved_bytes + (mapped ? mapping_bytes : 0) &&
         after.other_committed_bytes == before.other_committed_bytes + pages * page_bytes &&
         after.anonymous_used == before.anonymous_used &&
         after.anonymous_committed_bytes == before.anonymous_committed_bytes,
         "pager_capacity_matches_residency");
}

void page_matches(u64 index) {
    const auto* data = reinterpret_cast<const volatile u8*>(address + index * page_bytes);
    for (u64 i = 0; i < page_bytes; ++i) {
        const u64 offset = index * page_bytes + i;
        if (data[i] != (offset < file_bytes ? expected_byte(offset) : 0))
            fail("mapped_file_content", static_cast<i64>(offset));
    }
}

void read_two_pages(file::client& files, const char* moved, u32 baseline, const vm_capacity_info& vm_before) {
    u32 old_handle = 0, size = 0, version = 0;
    expect(files.open(moved, file::write_only | file::open_truncate, old_handle, size, version),
           static_cast<i64>(file::status::busy), "renamed_inode_still_pinned");

    pipe_handles pipe{};
    expect(sdk::syscall(sys_pipe_create, reinterpret_cast<u64>(&pipe)), 0, "pipe_create");
    expect(sdk::syscall(sys_pipe_write, pipe.write_token, address, 1),
           process_error_invalid, "cold_file_page_rejects_syscall_copyin");
    expect(owned_pages(), baseline, "cold_syscall_keeps_zero_residency");

    page_matches(0);
    expect(owned_pages(), baseline + 1, "first_cpu_fault_adds_one_page");
    expect_pager_usage(vm_before, true, 1);
    page_matches(0);
    expect(owned_pages(), baseline + 1, "repeat_keeps_residency");
    u8 first = 0;
    expect(sdk::syscall(sys_pipe_write, pipe.write_token, address, 1), 1, "resident_page_allows_copyin");
    expect(sdk::syscall(sys_pipe_read, pipe.read_token, reinterpret_cast<u64>(&first), 1), 1, "pipe_read");
    expect(first, expected_byte(0), "pipe_byte");
    expect(sdk::syscall(sys_pipe_close, pipe.read_token), 0, "pipe_close_read");
    expect(sdk::syscall(sys_pipe_close, pipe.write_token), 0, "pipe_close_write");
    page_matches(2);
    expect(owned_pages(), baseline + 2, "partial_eof_adds_one_page");
    expect_pager_usage(vm_before, true, 2);
    receipt("F22_PAGER_CLIENT_RESIDENCY", 1, 2);
}
}

extern "C" int xos_user_main(const xos::startup_info* startup) {
    using namespace pager_fixture;
    expect(startup->argc, 7, "client_arguments");
    const auto argv = reinterpret_cast<const char* const*>(startup->argv);
    const u64 endpoint = accept_pager(parse(argv[2]), parse(argv[3]));
    ipc_v1_call ordinary{};
    ordinary.handle = endpoint;
    ordinary.deadline_ns = now() + 100'000'000;
    const i64 rejected = ipc_v1::call(ordinary);
    need(rejected == static_cast<i64>(ipc_v1_error::denied) ||
         rejected == static_cast<i64>(ipc_v1_error::invalid_argument), "ordinary_call_cannot_queue_fault");

    const u32 baseline = owned_pages();
    const auto vm_before = vm_usage();
    const u64 timeout = sdk::equal(argv[1], "timeout") ? short_timeout : long_timeout;
    expect(sdk::vm_map_pager(address + 1, mapping_bytes, endpoint, cookie, timeout),
           vm_error_invalid, "unaligned_map_keeps_delegate");
    expect(sdk::vm_map_pager(address, mapping_bytes, endpoint, cookie, timeout),
           static_cast<i64>(address), "map_read_only_pager");
    expect(owned_pages(), baseline, "map_starts_nonresident");
    expect_pager_usage(vm_before, true, 0);
    need(sdk::vm_unmap_pager(address, page_bytes) < 0, "partial_unmap_rejected");
    receipt("F22_PAGER_CLIENT_MAPPED", sdk::pid(), baseline);

    file::client files;
    need(files.init(), "client_files");
    gate(files, argv[4]);
    if (sdk::equal(argv[1], "cold_unmap")) {
        expect(sdk::vm_unmap_pager(address, mapping_bytes), 0, "unmap_without_touch");
        expect(owned_pages(), baseline, "cold_unmap_keeps_zero_residency");
        expect_pager_usage(vm_before, false, 0);
        expect(sdk::vm_reserve(address, mapping_bytes, page_bytes, true),
               static_cast<i64>(address), "cold_unmap_releases_address");
        expect(sdk::vm_change(vm_operation::unmap, address, mapping_bytes), 0, "release_test_reservation");
        receipt("F22_PAGER_COLD_UNMAP", sdk::pid(), 0);
        gate(files, argv[6]);
        expect(owned_pages(), baseline, "cold_unmap_remains_reclaimed");
        receipt("F22_PAGER_CLIENT_DONE", sdk::pid(), 0);
        return 0;
    }
    if (sdk::equal(argv[1], "warm_death")) {
        page_matches(0);
        expect(owned_pages(), baseline + 1, "warm_page_added");
        receipt("F22_PAGER_WARM", sdk::pid(), 1);
        gate(files, argv[6]);
        page_matches(0);
        expect(owned_pages(), baseline + 1, "warm_page_survives_pager_death");
        expect_pager_usage(vm_before, true, 1);
        receipt("F22_PAGER_WARM_SURVIVED", sdk::pid(), 1);
        (void)*reinterpret_cast<const volatile u8*>(address + 2 * page_bytes);
        fail("cold_page_survived_pager_death");
    }
    if (sdk::equal(argv[1], "basic")) {
        read_two_pages(files, argv[5], baseline, vm_before);
        expect(sdk::vm_unmap_pager(address, mapping_bytes), 0, "unmap_entire_pager");
        expect(owned_pages(), baseline, "unmap_reclaims_client_data_pages");
        expect_pager_usage(vm_before, false, 0);
        receipt("F22_PAGER_CLIENT_DONE", sdk::pid(), 2);
        return 0;
    }
    if (sdk::equal(argv[1], "write")) {
        sdk::print("F22_PAGER_DENIED_WRITE\n");
        *reinterpret_cast<volatile u8*>(address) = 0;
    } else if (sdk::equal(argv[1], "execute")) {
        sdk::print("F22_PAGER_DENIED_EXECUTE\n");
        reinterpret_cast<void (*)()>(address)();
    } else {
        sdk::print("F22_PAGER_CLIENT_TOUCH\n");
        (void)*reinterpret_cast<const volatile u8*>(address);
    }
    fail("terminal_client_remained_runnable");
}
