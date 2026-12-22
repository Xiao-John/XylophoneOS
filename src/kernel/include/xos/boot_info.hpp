// SPDX-License-Identifier: MIT AND LicenseRef-MITNC-1.0
// Historical MIT content and prior Apache-2.0 grants are retained.
#pragma once
#include <xos/types.hpp>

namespace xos {
// Normalized data owned by the loader; valid until the kernel copies it.
// Firmware-specific records and callbacks never cross this boundary.
inline constexpr u64 boot_magic = 0x314f464e49534f58;
inline constexpr u32 boot_version = 1;
inline constexpr u32 max_memory_regions = 64;
enum class firmware_kind : u32 { bios = 1, uefi = 2 };
enum class memory_kind : u32 { usable = 1, reserved = 2, acpi_reclaim = 3,
                              acpi_nvs = 4, bad = 5 };
struct memory_region {
    u64 base;
    u64 length;
    memory_kind kind;
    u32 attributes; // bit 0: enabled; no firmware-specific extension bits
};
struct boot_info {
    u64 magic;
    u32 version;
    u32 size;
    u32 region_count;
    u32 region_stride;
    u64 reserved_low_end;
    u64 kernel_start;
    u64 kernel_end;
    firmware_kind firmware;
    u32 flags; // bit 0: memory map complete; other bits reserved
    u64 reserved; // optional normalized boot_payload_descriptor in reserved low RAM
};
static_assert(sizeof(memory_region) == 24);
static_assert(sizeof(boot_info) == 64);
static_assert(__builtin_offsetof(boot_info, region_count) == 16);
static_assert(__builtin_offsetof(boot_info, kernel_start) == 32);
static_assert(__builtin_offsetof(boot_info, firmware) == 48);
// Boot data has no firmware record or instruction-set dependency.
inline constexpr u64 boot_payload_magic = 0x31444c50534f5858ull; // XXOSPLD1
// The descriptor is an opaque physical RAM extent; firmware/transport profiles
// impose their own address and on-disk format bounds, not a 32 MiB ABI window.
struct boot_payload_descriptor {
    u64 magic;
    u64 address;
    u64 size;
};
static_assert(sizeof(boot_payload_descriptor) == 24);
inline constexpr u32 boot_display_version = 2;
struct boot_display {
    u32 version, size, width, height, stride, format;
    u64 physical, bytes;
    u32 status, reserved; // 1 ready, 0 absent/unsupported; no firmware structures
};
static_assert(sizeof(boot_display) == 48);
inline constexpr u32 boot_info_display_size = sizeof(boot_info) + sizeof(boot_display);
// Version 3 retains the v1 header and v2 display record at their old offsets.
// Firmware tables are consumed by the loader. Only bounded, normalized facts
// cross the boundary; an unsupported table is distinct from an absent table.
inline constexpr u32 boot_platform_version = 3;
inline constexpr u32 boot_cpu_capacity = 4;
struct boot_cpu_topology {
    u32 version, size, status, count; // status: 0 absent, 1 xAPIC, 2 unsupported
    u64 interrupt_controller_address;
    u32 hardware_ids[boot_cpu_capacity];
    u32 reserved[2];
};
struct boot_dma_remapping {
    u64 register_base;
    u32 status; // 0 absent, 1 segment-0 unit covers all root endpoints, 2 unsupported
    u32 host_address_bits;
};
static_assert(sizeof(boot_cpu_topology) == 48);
static_assert(sizeof(boot_dma_remapping) == 16);
inline constexpr u32 boot_info_platform_size = boot_info_display_size +
    sizeof(boot_cpu_topology) + sizeof(boot_dma_remapping);
static_assert(boot_info_platform_size == 176);
inline bool boot_has_display(const boot_info& info) {
    return (info.version == boot_display_version && info.size == boot_info_display_size) ||
           (info.version == boot_platform_version && info.size == boot_info_platform_size);
}
inline const boot_cpu_topology* boot_cpus(const boot_info& info) {
    return info.version == boot_platform_version && info.size == boot_info_platform_size
        ? reinterpret_cast<const boot_cpu_topology*>(reinterpret_cast<const u8*>(&info) +
                                                      boot_info_display_size) : nullptr;
}
inline const boot_dma_remapping* boot_dma(const boot_info& info) {
    return info.version == boot_platform_version && info.size == boot_info_platform_size
        ? reinterpret_cast<const boot_dma_remapping*>(reinterpret_cast<const u8*>(&info) +
            boot_info_display_size + sizeof(boot_cpu_topology)) : nullptr;
}
enum class boot_error { none, invalid_header, invalid_map, kernel_not_usable };
boot_error validate_boot_info(const boot_info& info, const memory_region* regions);
}
