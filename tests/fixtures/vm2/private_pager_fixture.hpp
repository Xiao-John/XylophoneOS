// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#pragma once
#include "shared_pager_fixture.hpp"

namespace private_pager_fixture {
using namespace shared_pager_fixture;

enum class test_mode { cold, cold_copy, split, readonly, copyout, pressure };
inline test_mode parse_mode(const char* name) {
    if (sdk::equal(name, "cold")) return test_mode::cold;
    if (sdk::equal(name, "cold_copy")) return test_mode::cold_copy;
    if (sdk::equal(name, "split")) return test_mode::split;
    if (sdk::equal(name, "readonly")) return test_mode::readonly;
    if (sdk::equal(name, "copyout")) return test_mode::copyout;
    if (sdk::equal(name, "pressure")) return test_mode::pressure;
    fail("private_pager_mode");
}

inline bool crosses_pages(test_mode mode) { return mode == test_mode::copyout || mode == test_mode::pressure; }
constexpr u64 first_changed = 13;
constexpr u64 second_changed = 21;
constexpr u8 first_value = 0xac;
constexpr u8 second_value = 0xe7;
constexpr u8 payload[]{0xf1, 0xd2, 0xb3, 0x94, 0x75, 0x56, 0x37, 0x18};

inline i64 diagnostic(u32 operation) { return sdk::vm_change(static_cast<vm_operation>(operation), 0, 0); }

struct peer_link { u64 endpoint; ipc_channel control; };

inline peer_link accept_peer(const route& path) {
    peer_link link{};
    expect(ipc_v1::pager_endpoint_create(link.endpoint), 0, "private_create_pager_endpoint");
    expect(sdk::ipc_name_publish(path.name), 0, "private_publish_control");
    receipt(path.ready, sdk::pid(), link.endpoint);
    expect(sdk::ipc_name_accept(link.control), 0, "private_accept_control");
    u64 peer = 0, alias = 0;
    expect(sdk::ipc_endpoint_peer(link.control.receive, peer), 0, "private_authenticate_client");
    need(peer && peer != sdk::pid() && receive(link.control) == cookie, "private_ready_client");
    expect(ipc_v1::endpoint_delegate(link.endpoint, peer, badge, call_right, alias), 0, "private_delegate_endpoint");
    send(link.control, alias);
    need(receive(link.control) == badge, "private_delegate_ack");
    return link;
}

inline u64 connect_peer(const route& path, ipc_channel& stream, u64 provider, u64 source) {
    expect(sdk::ipc_name_connect(path.name, stream), 0, "private_connect_pager");
    u64 peer = 0, consent = 0, endpoint = 0;
    expect(sdk::ipc_endpoint_peer(stream.receive, peer), 0, "private_authenticate_pager");
    need(peer == provider, "private_expected_provider");
    expect(ipc_v1::delegation_authorize(peer, ipc_v1_object_kind::endpoint, call_right, consent, source, badge),
           0, "private_accept_call_right");
    send(stream, cookie);
    const u64 alias = receive(stream);
    expect(ipc_v1::delegation_finish(consent, endpoint), 0, "private_finish_consent");
    need(endpoint && endpoint == alias, "private_confirm_alias");
    send(stream, badge);
    return endpoint;
}
}
