// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#pragma once
#include <xos/apple_vz_boot.hpp>

namespace xos::apple_vz {
// The paired loader checks the ACPI topology before ExitBootServices.
inline constexpr u64 distributor = 0x10000000, redistributor = 0x10010000;
inline constexpr u64 ecam = 0x40000000;
inline constexpr u64 mmio32 = 0x50000000, mmio32_end = 0x6ffe0000;
inline constexpr u64 mmio64 = 0x100000000, mmio64_end = 0x1000000000;
inline constexpr u32 host_identity = 0x1a05106b;
}

namespace xos::platform {
void set_cpu_topology(const apple_vz::cpu_topology& cpus);
void set_boot_utc(u64 seconds);
}
