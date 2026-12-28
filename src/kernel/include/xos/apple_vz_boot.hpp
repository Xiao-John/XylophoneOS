// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#pragma once
#include <xos/boot_info.hpp>

namespace xos::apple_vz {
// Private to the paired loader and kernel. The public v1 header is unchanged.
inline constexpr u64 boot_signature = 0x315a56454c505041ull;
inline constexpr u64 no_time = ~u64{0};
struct boot_record {
    u64 magic;
    u32 version, size;
    u64 esp_instance, utc_seconds;
};
inline constexpr u32 topology_capacity = 16;
struct cpu_topology {
    u32 count, reserved;
    u64 affinity[topology_capacity];
};
struct handoff {
    boot_info header;
    memory_region regions[max_memory_regions];
    boot_record record;
    cpu_topology cpus;
};
static_assert(sizeof(boot_record) == 32 && __builtin_offsetof(handoff, record) == 1600);
static_assert(sizeof(cpu_topology) == 136 && __builtin_offsetof(handoff, cpus) == 1632);
static_assert(sizeof(handoff) <= 4096);
inline bool valid(const boot_record& value) {
    return value.magic == boot_signature && value.version == 1 && value.size == sizeof(value) &&
           value.esp_instance > 1 && value.esp_instance <= 256;
}
}
