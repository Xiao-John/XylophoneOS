// SPDX-License-Identifier: Apache-2.0
#include "file_pager_fixture.hpp"

namespace {
using namespace pager_fixture;

alignas(page_bytes) u8 data[page_bytes];

u64 connect_receiver(u64 endpoint) {
    expect(sdk::ipc_name_publish(control_name), 0, "publish_control");
    receipt("F22_PAGER_SERVICE_READY", sdk::pid(), endpoint);
    ipc_channel channel{};
    expect(sdk::ipc_name_accept(channel), 0, "accept_client_control");
    u64 peer = 0;
    expect(sdk::ipc_endpoint_peer(channel.receive, peer), 0, "authenticate_client");
    need(peer != 0 && receive(channel) == cookie, "client_authorization_ready");
    u64 alias = 0;
    expect(ipc_v1::endpoint_delegate(endpoint, peer, badge, call_right, alias), 0, "delegate_call_only");
    need(alias != 0, "delegate_handle");
    send(channel, alias);
    need(receive(channel) == badge, "client_acknowledges_delegation");
    expect(sdk::ipc_channel_close(channel.receive), 0, "close_control_pair");
    expect(sdk::ipc_name_unpublish(control_name), 0, "unpublish_control");
    return peer;
}
}

extern "C" int xos_user_main(const xos::startup_info* startup) {
    using namespace pager_fixture;
    expect(startup->argc, 5, "service_arguments");
    const auto argv = reinterpret_cast<const char* const*>(startup->argv);
    const bool basic = sdk::equal(argv[1], "basic");
    const bool timeout = sdk::equal(argv[1], "timeout");
    const bool killed_client = sdk::equal(argv[1], "kill_client");
    const bool killed_pager = sdk::equal(argv[1], "kill_pager");
    const bool held = timeout || killed_client || killed_pager;

    file::client files;
    need(files.init(), "service_files");
    u32 source = 0, size = 0, version = 0;
    expect(files.open(argv[2], file::read_only, source, size, version), 0, "open_source");
    file::retained_page_source pages(files);
    expect(pages.retain(source), 0, "retain_page_source");
    expect(files.close(source), 0, "close_original_source");
    need(pages.size() == file_bytes && pages.inode() != 0, "pin_identity");
    const u32 inode = pages.inode();

    u64 endpoint = 0;
    expect(ipc_v1::pager_endpoint_create(endpoint), 0, "create_pager_endpoint");
    const u64 peer = connect_receiver(endpoint);
    receipt("F22_PAGER_RECEIVING", sdk::pid(), peer);
    u32 faults = 0;
    for (;;) {
        ipc_v1_page_fault_message fault{};
        u64 token = 0, observed_badge = 0;
        const i64 result = ipc_v1::pager_receive(endpoint, fault, token, observed_badge, now() + long_timeout);
        if (result == static_cast<i64>(ipc_v1_error::closed) ||
            result == static_cast<i64>(ipc_v1_error::invalid_handle)) break;
        expect(result, 0, "receive_cpu_fault");
        const u64 expected_index = faults == 1 ? 2 : 0;
        need((basic || held) && faults < (basic ? 2u : 1u) && fault.page_index == expected_index &&
            fault.backing_cookie == cookie && observed_badge == badge && fault.deadline_ns > now(),
            "expected_fault_coordinates");
        ++faults;
        receipt("F22_PAGER_PENDING", fault.page_index, fault.deadline_ns);
        if (faults == 1) gate(files, argv[3]);
        const i64 expected_bytes = expected_index == 2 ? 37 : static_cast<i64>(page_bytes);
        expect(pages.read_page(fault.page_index * page_bytes, data), expected_bytes, "read_retained_file_page");
        const auto source_page = reinterpret_cast<u64>(data);
        if (timeout || killed_client) {
            expect(ipc_v1::pager_supply(token, source_page), static_cast<i64>(ipc_v1_error::stale_token),
                   "late_supply_rejected");
            receipt("F22_PAGER_STALE", fault.page_index, faults);
            continue;
        }
        ipc_v1_reply ordinary{};
        ordinary.reply_token = token;
        need(ipc_v1::reply(ordinary) < 0, "ordinary_reply_cannot_supply");
        expect(ipc_v1::pager_supply(token, source_page), 0, "supply_read_only_page");
        expect(ipc_v1::pager_supply(token, source_page), static_cast<i64>(ipc_v1_error::stale_token),
               "duplicate_supply_rejected");
        receipt("F22_PAGER_SUPPLIED", fault.page_index, static_cast<u64>(expected_bytes));
    }
    expect(faults, basic ? 2 : held ? 1 : 0, "fault_count");
    expect(pages.close(), 0, "close_content_pin");
    if (basic) {
        u32 handle = 0, attr = 0, reopened_inode = 0;
        expect(files.open(argv[4], file::write_only | file::open_truncate, handle, size, version), 0, "truncate_after_unmap");
        expect(files.fstat(handle, size, attr, reopened_inode), 0, "truncated_inode");
        need(size == 0 && reopened_inode == inode, "old_inode_unlocks_after_unmap");
        expect(files.close(handle), 0, "close_truncated_inode");
    }
    receipt("F22_PAGER_SERVICE_DONE", sdk::pid(), faults);
    return 0;
}
