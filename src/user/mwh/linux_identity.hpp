// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#pragma once
#include <xos/abi_types.hpp>

namespace xos::mwh {
// Each launch owns a PID namespace. The initial process is PID 1, with
// three independently waitable children and no shared IDs across launches.
inline constexpr u32 linux_process_limit = 4;
struct linux_credentials {
    i32 pid;
    u32 uid, gid;
};
static_assert(sizeof(linux_credentials) == 12);
inline constexpr linux_credentials instance_credentials{1, 1000, 1000};
}
