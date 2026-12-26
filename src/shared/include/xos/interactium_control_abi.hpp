// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#pragma once
#include <xos/abi_types.hpp>

namespace xos::interactium::control_wire {
// Private user-space protocol over controller-created sys81 channels. Discovery
// names, PIDs in client messages, and the public window protocol confer no grant.
inline constexpr u32 version = 1;
inline constexpr u32 launch_activation = 1;
inline constexpr u32 admission_capacity = 4;
inline constexpr u64 handshake_ns = 2'000'000'000;
inline constexpr u64 control_ns = 5'000'000'000;
enum class operation : u32 {
    initialize = 1, authorize = 2, revoke = 3, attach_launcher = 4, detach_launcher = 5,
    resource_snapshot = 6,
};
enum class client_role : u32 { none = 0, application = 1, desktop = 2 };
struct request {
    u32 version, size;
    operation action;
    u32 flags;
    u64 sequence, pid, image_generation;
    client_role role;
    u32 incoming, outgoing, reserved;
};
struct response { u32 version, size; u64 sequence; i64 result; u64 reserved; };
struct resource_count { u32 used, capacity; };
struct resource_response {
    response header;
    u64 sampled_at_ns;
    resource_count grants, attached_grants, sessions, windows, drawables, pending_inputs;
    u64 reserved;
};
static_assert(sizeof(request) == 56 && sizeof(response) == 32);
static_assert(sizeof(resource_response) == 96);
}
