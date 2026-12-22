// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#pragma once
#include <xos/abi_types.hpp>

namespace xos::mwh {
// One authenticated, controlled process per instance. Its threads share
// the launcher credentials and can create only local pairs with each other.
struct linux_credentials {
    i32 pid;
    u32 uid, gid;
};
static_assert(sizeof(linux_credentials) == 12);
inline constexpr linux_credentials instance_credentials{1, 1000, 1000};
}
