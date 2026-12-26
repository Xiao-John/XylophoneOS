// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include "private_pager_fixture.hpp"

namespace {
using namespace private_pager_fixture;

alignas(page_bytes) u8 source[2 * page_bytes];

void unique(bool enabled, const char* phase) {
    if (!enabled) return;
    const i64 count = diagnostic(0xfff7);
    need(count > 0, "private_count_unique_user_pages");
    receipt(phase, sdk::pid(), static_cast<u64>(count));
}

void supply(const peer_link& peer, u64 page, u64 grant, u32 grant_page) {
    ipc_v1_page_fault_message fault{};
    u64 token = 0, attached_badge = 0;
    expect(ipc_v1::pager_receive(peer.endpoint, fault, token, attached_badge, now() + long_timeout), 0,
           "private_receive_cpu_page_fault");
    need(fault.backing_cookie == cookie && attached_badge == badge && fault.page_index == page &&
         fault.deadline_ns > now(), "private_fault_binding");
    const i64 result = grant ? ipc_v1::pager_supply_grant(token, grant, grant_page)
                             : ipc_v1::pager_supply(token, reinterpret_cast<u64>(source));
    expect(result, 0, "private_supply_page");
}

void warm(const peer_link& peer, test_mode test, u64 grant) {
    send(peer.control, 1);
    if (crosses_pages(test)) supply(peer, 1, grant, 0);
    supply(peer, final_page, grant, crosses_pages(test) ? 1u : 0u);
    need(receive(peer.control) == 2, "private_client_warmed");
}
}

extern "C" int xos_user_main(const xos::startup_info* startup) {
    using namespace private_pager_fixture;
    expect(startup->argc, 5, "private_provider_arguments");
    const auto argv = reinterpret_cast<const char* const*>(startup->argv);
    const test_mode test = parse_mode(argv[1]);
    const char* const prefix = argv[3];
    const bool probe = sdk::equal(argv[4], "probe");
    if (probe) expect(diagnostic(0xfff9), 0, "private_enable_unique_counter");

    file::client files;
    need(files.init(), "private_provider_files");
    u32 handle = 0, size = 0, version = 0;
    expect(files.open(argv[2], file::read_only, handle, size, version), 0, "private_open_pager_file");
    file::retained_page_source pin(files);
    expect(pin.retain(handle), 0, "private_retain_file");
    expect(files.close(handle), 0, "private_close_open_source");
    need(pin.size() == file_bytes && size == file_bytes && pin.inode(), "private_pin_identity");
    if (crosses_pages(test)) expect(pin.read_page(page_bytes, source), page_bytes, "private_read_first_page");
    expect(pin.read_page(final_page * page_bytes, source + (crosses_pages(test) ? page_bytes : 0)), tail_bytes,
           "private_read_tail_page");

    const auto first = accept_peer(routes[0]);
    const auto second = accept_peer(routes[1]);
    wait_gate(files, prefix, 'g');
    unique(probe, "F22_PRIVATE_UNIQUE_BASE");
    const u64 length = tail_bytes + (crosses_pages(test) ? page_bytes : 0);
    const u64 grant = test == test_mode::cold_copy ? 0
        : make_grant(reinterpret_cast<u64>(source), length, read_grant | manage_grant);
    unique(probe, "F22_PRIVATE_UNIQUE_BACKING");
    warm(first, test, grant);
    unique(probe, "F22_PRIVATE_UNIQUE_WARM_A");
    warm(second, test, grant);
    unique(probe, "F22_PRIVATE_UNIQUE_WARM_B");
    send(first.control, 3);
    need(receive(first.control) == 4, "private_ack_mutator");
    unique(probe, "F22_PRIVATE_UNIQUE_WRITE_A");
    send(second.control, 3);
    need(receive(second.control) == 4, "private_ack_independent_observer");
    unique(probe, "F22_PRIVATE_UNIQUE_OBSERVED_B");
    send(first.control, 5);
    send(second.control, 5);
    need(receive(first.control) == 6 && receive(second.control) == 6, "private_ack_release_controls");
    for (const auto& path : routes)
        expect(sdk::ipc_name_unpublish(path.name), 0, "private_unpublish_control");

    wait_gate(files, prefix, 'r');
    if (grant) expect(ipc_v1::grant_release(grant), 0, "private_release_immutable_backing_handle");
    unique(probe, "F22_PRIVATE_UNIQUE_RELEASED");
    receipt("F22_PRIVATE_GRANT_RELEASED", sdk::pid(), grant ? 1 : 0);
    wait_gate(files, prefix, 'z');
    expect(pin.close(), 0, "private_release_pin");
    receipt("F22_PRIVATE_PROVIDER_DONE", sdk::pid(), 0);
    return 0;
}
