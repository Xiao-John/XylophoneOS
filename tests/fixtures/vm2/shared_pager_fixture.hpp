// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#pragma once
#include "file_pager_fixture.hpp"

namespace shared_pager_fixture {
using namespace pager_fixture;

enum class scenario { shared, legacy, loss, permissions, quota };
inline scenario mode(const char* name) {
    if (sdk::equal(name, "shared")) return scenario::shared;
    if (sdk::equal(name, "legacy")) return scenario::legacy;
    if (sdk::equal(name, "loss")) return scenario::loss;
    if (sdk::equal(name, "permissions")) return scenario::permissions;
    if (sdk::equal(name, "quota")) return scenario::quota;
    fail("shared_scenario");
}

constexpr u32 read_grant = static_cast<u32>(ipc_v1_grant_right::read_mapping);
constexpr u32 write_grant = static_cast<u32>(ipc_v1_grant_right::write_mapping);
constexpr u32 manage_grant = static_cast<u32>(ipc_v1_grant_right::manage);
constexpr u32 delegate_grant = static_cast<u32>(ipc_v1_grant_right::delegate);
constexpr u64 final_page = 2;
constexpr u64 tail_bytes = 37;
constexpr u64 peer_stride = 16 * page_bytes;

struct route {
    const char* name;
    const char* ready;
    const char* mapped;
    const char* warm;
    const char* survived;
    const char* unmapped;
    char action_gate;
    u64 begin;
};
constexpr route routes[]{
    {"f22_shared_a", "F22_SHARED_READY_A", "F22_SHARED_MAPPED_A", "F22_SHARED_WARM_A",
     "F22_SHARED_SURVIVED_A", "F22_SHARED_UNMAPPED_A", 'x', address},
    {"f22_shared_b", "F22_SHARED_READY_B", "F22_SHARED_MAPPED_B", "F22_SHARED_WARM_B",
     "F22_SHARED_SURVIVED_B", "F22_SHARED_UNMAPPED_B", 'y', address + peer_stride},
};

inline void wait_gate(file::client& files, const char* prefix, char suffix) {
    char path[16]{};
    const usize length = sdk::length(prefix);
    need(length > 0 && length < sizeof(path) - 1, "shared_gate_path");
    for (usize i = 0; i < length; ++i) path[i] = prefix[i];
    path[length] = suffix;
    gate(files, path);
}

inline u64 make_grant(u64 source, u64 bytes, u32 rights) {
    u64 handle = 0, length = 0;
    expect(ipc_v1::grant_create(source, bytes, rights, handle, length), 0, "shared_make_grant");
    need(handle && length == bytes, "shared_grant_receipt");
    return handle;
}

inline i64 ipc_error(ipc_v1_error error) { return static_cast<i64>(error); }
}
