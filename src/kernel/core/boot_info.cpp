// SPDX-License-Identifier: MIT AND LicenseRef-MITNC-1.0
// Historical MIT content and prior Apache-2.0 grants are retained.
#include <xos/boot_info.hpp>
#include <xos/memory.hpp>

namespace xos {
boot_error validate_boot_info(const boot_info& info, const memory_region* regions) {
    if (info.magic != boot_magic || !((info.version == boot_version && info.size == sizeof(boot_info)) ||
          boot_has_display(info)) || info.region_stride != sizeof(memory_region) ||
        info.flags != 1 ||
        (info.firmware != firmware_kind::bios && info.firmware != firmware_kind::uefi) ||
        info.kernel_start < info.reserved_low_end || info.kernel_end <= info.kernel_start) {
        return boot_error::invalid_header;
    }
    if (const auto* cpus = boot_cpus(info)) {
        if (cpus->version != 1 || cpus->size != sizeof(*cpus) || cpus->status > 2 ||
            cpus->reserved[0] || cpus->reserved[1] || cpus->count > boot_cpu_capacity ||
            (cpus->status != 1 && (cpus->count || cpus->interrupt_controller_address)) ||
            (cpus->status == 1 && (!cpus->count || !cpus->interrupt_controller_address ||
                cpus->interrupt_controller_address >= (1ull << 32) ||
                cpus->interrupt_controller_address % 4096))) return boot_error::invalid_header;
        for (u32 i = 0; i < boot_cpu_capacity; ++i) {
            if (i >= cpus->count && cpus->hardware_ids[i]) return boot_error::invalid_header;
            if (i < cpus->count && cpus->hardware_ids[i] > 255) return boot_error::invalid_header;
            for (u32 j = 0; j < i && i < cpus->count; ++j)
                if (cpus->hardware_ids[i] == cpus->hardware_ids[j]) return boot_error::invalid_header;
        }
        const auto& dma = *boot_dma(info);
        if (dma.status > 2 || (dma.status != 1 && (dma.register_base || dma.host_address_bits)) ||
            (dma.status == 1 && (!dma.register_base || dma.register_base >= (1ull << 32) ||
                dma.register_base % 4096 || dma.host_address_bits < 32 || dma.host_address_bits > 64)))
            return boot_error::invalid_header;
    }
    if (regions == nullptr || info.region_count == 0 || info.region_count > max_memory_regions) {
        return boot_error::invalid_map;
    }
    bool kernel_covered = false;
    for (u32 i = 0; i < info.region_count; ++i) {
        const auto& region = regions[i];
        if (region.length == 0 || region.base > ~u64{0} - region.length ||
            region.attributes != 1 || static_cast<u32>(region.kind) < 1 ||
            static_cast<u32>(region.kind) > 5) {
            return boot_error::invalid_map;
        }
        const u64 end = region.base + region.length;
        for (u32 j = 0; j < i; ++j) {
            if (region.base < regions[j].base + regions[j].length && regions[j].base < end) {
                return boot_error::invalid_map;
            }
        }
        if (region.kind == memory_kind::usable && region.base <= info.kernel_start &&
            end >= info.kernel_end) {
            kernel_covered = true;
        }
    }
    if (!kernel_covered) { return boot_error::kernel_not_usable; }
    if (info.reserved != 0) {
        if (info.reserved < 4096 || info.reserved_low_end < sizeof(boot_payload_descriptor) ||
            info.reserved > info.reserved_low_end - sizeof(boot_payload_descriptor)) {
            return boot_error::invalid_header;
        }
        const auto& payload = *reinterpret_cast<const boot_payload_descriptor*>(info.reserved);
        const u64 physical_limit = supported_physical_address_limit();
        if (payload.magic != boot_payload_magic || payload.size == 0 ||
            payload.size > physical_limit || payload.address < info.reserved_low_end ||
            payload.address > physical_limit - payload.size ||
            (payload.address < info.kernel_end &&
             info.kernel_start < payload.address + payload.size)) { return boot_error::invalid_header; }
        bool payload_covered = false;
        for (u32 i = 0; i < info.region_count; ++i) {
            if (regions[i].kind == memory_kind::usable && regions[i].base <= payload.address &&
                regions[i].base + regions[i].length >= payload.address + payload.size) {
                payload_covered = true;
            }
        }
        if (!payload_covered) { return boot_error::invalid_header; }
    }
    return boot_error::none;
}
}
