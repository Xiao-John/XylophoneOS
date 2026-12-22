// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include "shared_pager_fixture.hpp"

namespace {
using namespace shared_pager_fixture;

alignas(page_bytes) u8 source[page_bytes];

struct connection { u64 endpoint, foreign; ipc_channel control; };

connection accept(const route& path, bool receive_foreign) {
    connection link{};
    expect(ipc_v1::pager_endpoint_create(link.endpoint), 0, "shared_create_endpoint");
    expect(sdk::ipc_name_publish(path.name), 0, "shared_publish_private_control");
    receipt(path.ready, sdk::pid(), link.endpoint);
    expect(sdk::ipc_name_accept(link.control), 0, "shared_accept_private_control");
    u64 peer = 0;
    expect(sdk::ipc_endpoint_peer(link.control.receive, peer), 0, "shared_authenticate_consumer");
    need(peer && peer != sdk::pid() && receive(link.control) == cookie, "shared_consumer_ready");
    u64 alias = 0;
    expect(ipc_v1::endpoint_delegate(link.endpoint, peer, badge, call_right, alias), 0, "shared_delegate_endpoint");
    send(link.control, alias);
    ipc_v1::grant_receive_state permission;
    if (receive_foreign) {
        link.foreign = receive(link.control);
        need(link.foreign != 0, "foreign_grant_offer");
        expect(permission.authorize(peer, read_grant, link.foreign), 0, "foreign_grant_authorize");
        send(link.control, 1);
    }
    need(receive(link.control) == badge, "shared_delegate_finished");
    if (receive_foreign) {
        expect(permission.finish(), 0, "foreign_grant_finish");
        need(permission.take_handle() == link.foreign, "foreign_read_only_handle_received");
    }
    return link;
}

u64 receive_fault(const connection& link, u64 page) {
    ipc_v1_page_fault_message fault{};
    u64 token = 0, incoming_badge = 0;
    expect(ipc_v1::pager_receive(link.endpoint, fault, token, incoming_badge, now() + long_timeout),
           0, "shared_receive_actual_cpu_fault");
    need(fault.backing_cookie == cookie && incoming_badge == badge && fault.page_index == page &&
         fault.deadline_ns > now(), "shared_fault_binding_and_deadline");
    return token;
}

void verify_rejections(u64 token, u64 grant, u64 foreign) {
    const u64 mutable_grant = make_grant(0, page_bytes, read_grant | write_grant | manage_grant);
    expect(ipc_v1::pager_supply_grant(token, mutable_grant, 0), ipc_error(ipc_v1_error::denied), "mutable_grant_rejected");
    expect(ipc_v1::grant_release(mutable_grant), 0, "release_mutable_test_grant");
    expect(ipc_v1::pager_supply_grant(token, mutable_grant, 0), ipc_error(ipc_v1_error::invalid_handle), "stale_grant_rejected");
    expect(ipc_v1::pager_supply_grant(token, foreign, 0), ipc_error(ipc_v1_error::denied), "foreign_grant_rejected");
    expect(ipc_v1::pager_supply_grant(token, grant, 1), ipc_error(ipc_v1_error::invalid_argument), "grant_page_bounds");
    receipt("F22_SHARED_NEGATIVES", sdk::pid(), 4);
}

void warm(const connection& link, scenario test, u64 grant, u64 foreign = 0) {
    send(link.control, 1);
    const u64 token = receive_fault(link, final_page);
    if (test == scenario::legacy) {
        expect(ipc_v1::pager_supply_grant(token, grant, 0), ipc_error(ipc_v1_error::denied), "legacy_rejects_grant_reply");
        expect(ipc_v1::pager_supply(token, reinterpret_cast<u64>(source)), 0, "legacy_same_token_copies");
    } else {
        if (foreign) verify_rejections(token, grant, foreign);
        expect(ipc_v1::pager_supply_grant(token, grant, 0), 0, "share_single_grant_page");
        expect(ipc_v1::pager_supply_grant(token, grant, 0), ipc_error(ipc_v1_error::stale_token), "shared_fault_token_single_use");
    }
    need(receive(link.control) == 2, "shared_ack_after_user_read");
}

void unique_pages(bool enabled, const char* marker) {
    if (!enabled) return;
    const i64 pages = sdk::vm_change(static_cast<vm_operation>(0xfff7), 0, 0);
    need(pages > 0, "shared_private_aggregate_count");
    receipt(marker, sdk::pid(), static_cast<u64>(pages));
}
}

extern "C" int xos_user_main(const xos::startup_info* startup) {
    using namespace shared_pager_fixture;
    expect(startup->argc, 5, "shared_provider_arguments");
    const auto argv = reinterpret_cast<const char* const*>(startup->argv);
    const scenario test = mode(argv[1]);
    const bool diagnostic = sdk::equal(argv[4], "probe");
    need(diagnostic || sdk::equal(argv[4], "ordinary"), "shared_diagnostic_profile");
    if (diagnostic) expect(sdk::vm_change(static_cast<vm_operation>(0xfff9), 0, 0), 0, "shared_enable_private_aggregate");

    file::client files;
    need(files.init(), "shared_provider_files");
    u32 handle = 0, size = 0, version = 0;
    expect(files.open(argv[2], file::read_only, handle, size, version), 0, "shared_open_native_file");
    file::retained_page_source pin(files);
    expect(pin.retain(handle), 0, "shared_retain_file");
    expect(files.close(handle), 0, "shared_close_original_file_description");
    need(size == file_bytes && pin.size() == file_bytes && pin.inode(), "shared_retained_identity");
    expect(pin.read_page(final_page * page_bytes, source), tail_bytes, "shared_read_file_tail_once");

    const auto left = accept(routes[0], false);
    const auto right = accept(routes[1], test == scenario::shared || test == scenario::legacy);
    const char* const prefix = argv[3];
    wait_gate(files, prefix, 'g');
    unique_pages(diagnostic, "F22_SHARED_UNIQUE_BASE");
    const u64 grant = make_grant(reinterpret_cast<u64>(source), tail_bytes, read_grant | manage_grant);
    u64 map_id = 0, map_length = 0;
    expect(ipc_v1::grant_map(grant, address, ipc_v1_grant_access::read_write, map_id, map_length),
           ipc_error(ipc_v1_error::denied), "immutable_grant_disallows_writable_alias");
    if (test != scenario::legacy) {
        auto* bytes = static_cast<volatile u8*>(source);
        for (u64 i = 0; i < tail_bytes; ++i) bytes[i] = 0;
    }
    unique_pages(diagnostic, "F22_SHARED_UNIQUE_BACKING");
    warm(left, test, grant, test == scenario::shared ? right.foreign : 0);
    unique_pages(diagnostic, "F22_SHARED_UNIQUE_A");
    warm(right, test, grant);
    unique_pages(diagnostic, "F22_SHARED_UNIQUE_B");
    send(left.control, 3);
    send(right.control, 3);
    need(receive(left.control) == 4 && receive(right.control) == 4, "shared_confirm_pair_warm");
    if (right.foreign) expect(ipc_v1::grant_release(right.foreign), 0, "shared_release_foreign_alias");
    for (const auto& entry : routes)
        expect(sdk::ipc_name_unpublish(entry.name), 0, "shared_unpublish_pager_control");

    wait_gate(files, prefix, 'r');
    expect(test == scenario::loss ? ipc_v1::grant_close(grant) : ipc_v1::grant_release(grant),
           0, "shared_drop_backing_grant_handle");
    unique_pages(diagnostic, "F22_SHARED_UNIQUE_GRANT_RELEASED");
    receipt("F22_SHARED_GRANT_RELEASED", sdk::pid(), 1);
    if (test == scenario::shared || test == scenario::legacy) {
        wait_gate(files, prefix, 'u');
        unique_pages(diagnostic, "F22_SHARED_UNIQUE_A_UNMAPPED");
        receipt("F22_SHARED_AFTER_A", sdk::pid(), 1);
        wait_gate(files, prefix, 'v');
        unique_pages(diagnostic, "F22_SHARED_UNIQUE_B_UNMAPPED");
        receipt("F22_SHARED_AFTER_B", sdk::pid(), 0);
    }
    if (test == scenario::quota) {
        const u64 token = receive_fault(left, 0);
        expect(pin.read_page(0, source), page_bytes, "shared_read_quota_control_page");
        const u64 another = make_grant(reinterpret_cast<u64>(source), page_bytes, read_grant | manage_grant);
        expect(ipc_v1::pager_supply_grant(token, another, 0), ipc_error(ipc_v1_error::resources), "shared_consumer_quota_denial");
        expect(ipc_v1::grant_release(another), 0, "shared_reclaim_denied_backing");
        expect(ipc_v1::pager_fail(token), 0, "shared_quota_failure_completes_same_token");
        receipt("F22_SHARED_QUOTA_DENIED", sdk::pid(), 1);
    }
    wait_gate(files, prefix, 'z');
    expect(pin.close(), 0, "shared_release_file_pin");
    receipt("F22_SHARED_PROVIDER_DONE", sdk::pid(), 0);
    return 0;
}
