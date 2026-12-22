// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include "multi_file_pager_fixture.hpp"

namespace {
using namespace multi_pager_fixture;

alignas(page_bytes) u8 data[page_bytes];

void delegate(u64 endpoint, const region& mapping) {
    expect(sdk::ipc_name_publish(mapping.service), 0, "publish_region_control");
    receipt("F22_MULTI_PROVIDER_READY", sdk::pid(), endpoint);
    ipc_channel channel{};
    expect(sdk::ipc_name_accept(channel), 0, "accept_region_control");
    u64 peer = 0;
    expect(sdk::ipc_endpoint_peer(channel.receive, peer), 0, "authenticate_client");
    need(peer != 0 && receive(channel) == cookie, "client_authorization_ready");
    u64 alias = 0;
    expect(ipc_v1::endpoint_delegate(endpoint, peer, badge, call_right, alias), 0, "delegate_region");
    need(alias != 0, "region_delegate_handle");
    send(channel, alias);
    need(receive(channel) == badge, "client_acknowledges_region");
    expect(sdk::ipc_channel_close(channel.receive), 0, "close_region_control");
    expect(sdk::ipc_name_unpublish(mapping.service), 0, "unpublish_region_control");
}
}

extern "C" int xos_user_main(const xos::startup_info* startup) {
    using namespace multi_pager_fixture;
    expect(startup->argc, 3, "provider_arguments");
    const auto argv = reinterpret_cast<const char* const*>(startup->argv);
    const bool left = sdk::equal(argv[1], "left");
    need(left || sdk::equal(argv[1], "right"), "provider_region");
    const auto& mapping = left ? first : second;
    file::client files;
    need(files.init(), "provider_files");
    u32 token = 0, size = 0, version = 0;
    expect(files.open(argv[2], file::read_only, token, size, version), 0, "open_region_file");
    file::retained_page_source pages(files);
    expect(pages.retain(token), 0, "retain_region_file");
    expect(files.close(token), 0, "close_region_source");
    need(pages.size() == file_bytes && pages.inode() != 0, "region_file_identity");
    const u32 inode = pages.inode();

    u64 endpoint = 0;
    expect(ipc_v1::pager_endpoint_create(endpoint), 0, "region_pager_endpoint");
    delegate(endpoint, mapping);
    u32 count = 0;
    for (;;) {
        ipc_v1_page_fault_message fault{};
        u64 reply = 0, incoming_badge = 0;
        const i64 status = ipc_v1::pager_receive(endpoint, fault, reply, incoming_badge, now() + long_timeout);
        if (status == static_cast<i64>(ipc_v1_error::closed) ||
            status == static_cast<i64>(ipc_v1_error::invalid_handle)) break;
        expect(status, 0, "receive_region_fault");
        need(fault.backing_cookie == cookie && incoming_badge == badge && fault.deadline_ns > now() &&
            (fault.page_index == 0 || fault.page_index == 2), "region_fault_identity");
        const i64 available = fault.page_index == 2 ? 37 : static_cast<i64>(page_bytes);
        expect(pages.read_page(fault.page_index * page_bytes, data), available, "read_region_page");
        expect(ipc_v1::pager_supply(reply, reinterpret_cast<u64>(data)), 0, "supply_region_page");
        ++count;
        receipt("F22_MULTI_SUPPLIED", sdk::pid(), fault.page_index);
    }
    expect(pages.close(), 0, "close_region_pin");
    expect(files.open(argv[2], file::write_only | file::open_truncate, token, size, version), 0, "region_pin_released");
    u32 attributes = 0, after_inode = 0;
    expect(files.fstat(token, size, attributes, after_inode), 0, "retired_region_inode");
    need(size == 0 && after_inode == inode, "same_region_inode_truncates");
    expect(files.close(token), 0, "close_truncated_region_file");
    receipt("F22_MULTI_PROVIDER_DONE", sdk::pid(), count);
    return 0;
}
