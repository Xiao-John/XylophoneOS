// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include <xos/sdk.hpp>

extern "C" int xos_user_main(const xos::startup_info*) {
    using namespace xos;
    ipc_channel channel{};
    if (sdk::ipc_channel_create(0, channel) != 0 || channel.send == 0 || channel.receive == 0) {
        return 10;
    }
    u64 peer = 0;
    ipc_peer_budget_snapshot budget{};
    if (sdk::ipc_endpoint_peer(channel.send, peer) || !peer ||
        sdk::ipc_endpoint_peer_budget(channel.receive, budget) || budget.peer_pid != peer ||
        !budget.image_generation || budget.version != ipc_peer_budget_version ||
        budget.size != sizeof(budget) || budget.domain_count > ipc_peer_budget_max_domains || budget.reserved)
        return 13;
    for (u32 i = 0; i < ipc_peer_budget_max_domains; ++i) {
        if (i < budget.domain_count) {
            if (!budget.domain_ids[i] || (i && budget.domain_ids[i] <= budget.domain_ids[i - 1])) return 14;
        } else if (budget.domain_ids[i]) return 14;
    }
    ipc_peer_budget_snapshot invalid{};
    invalid.version = ipc_peer_budget_version; invalid.size = sizeof(invalid); invalid.reserved = 1;
    if (sdk::syscall(sys_ipc_endpoint, static_cast<u64>(ipc_endpoint_action::query_peer_budget),
                     channel.send, reinterpret_cast<u64>(&invalid)) != process_error_invalid || invalid.reserved != 1)
        return 15;
    constexpr char payload[] = "endpoint-probe";
    if (sdk::ipc_wait(channel.send, ipc_wait_mode::send) != 0 ||
        sdk::ipc_wait(channel.send, ipc_wait_mode::receive) >= 0 ||
        sdk::ipc_send(channel.receive, payload, sizeof(payload)) >= 0 ||
        sdk::ipc_send(channel.send, payload, sizeof(payload)) != 0 ||
        sdk::ipc_send(channel.send, payload, sizeof(payload)) != ipc_error_full) {
        return 11;
    }
    if (sdk::ipc_channel_revoke(channel.send) != 0 ||
        sdk::ipc_send(channel.send, payload, sizeof(payload)) >= 0) {
        return 12;
    }
    budget.peer_pid = 0xfeed;
    if (sdk::ipc_endpoint_peer_budget(channel.send, budget) != process_error_denied || budget.peer_pid != 0xfeed)
        return 16;
    sdk::print("IPC_ENDPOINT_PASS\n");
    return 0;
}
