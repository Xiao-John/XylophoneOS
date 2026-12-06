// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <xos/abi_types.hpp>

namespace xos {
// sys84 query_peer_budget=4 authenticates the peer through an existing generic
// endpoint. Input contains only version/size; every other byte must be zero.
inline constexpr u32 ipc_peer_budget_version = 1;
inline constexpr u32 ipc_peer_budget_max_domains = 32;
struct ipc_peer_budget_snapshot {
    u32 version, size;
    u64 peer_pid, image_generation;
    u32 domain_count, reserved;
    // All inherited stable domain IDs, ascending. Zero domains is a valid
    // unbudgeted peer, not a new identity or a grant of unbounded resources.
    u64 domain_ids[ipc_peer_budget_max_domains];
};
static_assert(sizeof(ipc_peer_budget_snapshot) == 288);
}
