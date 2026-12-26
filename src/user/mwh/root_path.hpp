// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#pragma once
#include <xos/abi_types.hpp>
namespace xos::mwh {
inline constexpr const char *root_path = "/mwh/rootfs";
bool root_name(const char *input, char *output, u32 capacity);
} // namespace xos::mwh
