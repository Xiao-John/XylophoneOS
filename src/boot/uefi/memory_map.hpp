// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#pragma once
#include <xos/boot_info.hpp>
#include "uefi_types.hpp"

namespace xos::uefi {

inline memory_kind classify_uefi_memory(u32 type) {
    switch (type) {
    case efi_conventional_memory:
    case efi_boot_services_code:
    case efi_boot_services_data:
    case efi_loader_code:
    case efi_loader_data:
        return memory_kind::usable;
    case efi_acpi_reclaim_memory:
        return memory_kind::acpi_reclaim;
    case efi_acpi_memory_nvs:
        return memory_kind::acpi_nvs;
    case efi_unusable_memory:
        return memory_kind::bad;
    default:
        return memory_kind::reserved;
    }
}

inline u32 kind_priority(memory_kind kind) {
    // Conservative precedence: bad > reserved > acpi_nvs > acpi_reclaim > usable.
    switch (kind) {
    case memory_kind::bad: return 5;
    case memory_kind::reserved: return 4;
    case memory_kind::acpi_nvs: return 3;
    case memory_kind::acpi_reclaim: return 2;
    case memory_kind::usable: return 1;
    }
    return 4;
}

// Normalize a raw UEFI memory map into sorted, non-overlapping, coalesced
// xos::memory_region entries. Returns false on malformed input or overflow.
inline bool normalize_memory_map(const u8* map_bytes, u64 map_size, u64 descriptor_size,
                                 memory_region* out_regions, u32* out_count) {
    if (!map_bytes || !out_regions || !out_count ||
        descriptor_size < sizeof(efi_memory_descriptor) || map_size < descriptor_size ||
        map_size % descriptor_size || descriptor_size % alignof(efi_memory_descriptor) ||
        reinterpret_cast<u64>(map_bytes) % alignof(efi_memory_descriptor)) {
        return false;
    }
    constexpr u32 raw_capacity = 512;
    struct raw_span {
        u64 begin;
        u64 end;
        memory_kind kind;
    };
    raw_span spans[raw_capacity];
    u32 span_count = 0;

    for (u64 offset = 0; offset < map_size; offset += descriptor_size) {
        const auto* desc = reinterpret_cast<const efi_memory_descriptor*>(map_bytes + offset);
        if (desc->number_of_pages == 0 || desc->physical_start % 4096) return false;
        if (desc->number_of_pages > (~u64{0} / 4096ull)) return false;
        const u64 length = desc->number_of_pages * 4096ull;
        if (desc->physical_start > ~u64{0} - length) return false;
        const u64 begin = desc->physical_start;
        const u64 end = begin + length;
        const memory_kind kind = classify_uefi_memory(desc->type);
        if (span_count == raw_capacity) return false;
        spans[span_count++] = {begin, end, kind};
    }
    if (span_count == 0) return false;

    // Collect sorted unique boundary points to resolve any firmware overlap
    // conservatively (higher-priority non-usable kind wins).
    u64 points[raw_capacity * 2];
    u32 point_count = 0;
    for (u32 i = 0; i < span_count; ++i) {
        points[point_count++] = spans[i].begin;
        points[point_count++] = spans[i].end;
    }
    // Insertion sort on boundary points (small bounded count).
    for (u32 i = 1; i < point_count; ++i) {
        const u64 key = points[i];
        u32 j = i;
        while (j > 0 && points[j - 1] > key) {
            points[j] = points[j - 1];
            --j;
        }
        points[j] = key;
    }
    u32 unique_count = 0;
    for (u32 i = 0; i < point_count; ++i) {
        if (unique_count == 0 || points[i] != points[unique_count - 1]) {
            points[unique_count++] = points[i];
        }
    }

    u32 count = 0;
    for (u32 i = 0; i + 1 < unique_count; ++i) {
        const u64 seg_begin = points[i];
        const u64 seg_end = points[i + 1];
        if (seg_begin >= seg_end) continue;
        bool covered = false;
        memory_kind best = memory_kind::usable;
        for (u32 s = 0; s < span_count; ++s) {
            if (spans[s].begin <= seg_begin && spans[s].end >= seg_end) {
                if (!covered || kind_priority(spans[s].kind) > kind_priority(best)) {
                    best = spans[s].kind;
                    covered = true;
                }
            }
        }
        if (!covered) continue;
        if (count > 0 && out_regions[count - 1].kind == best &&
            out_regions[count - 1].base + out_regions[count - 1].length == seg_begin) {
            out_regions[count - 1].length += seg_end - seg_begin;
        } else {
            if (count == max_memory_regions) return false;
            out_regions[count++] = {seg_begin, seg_end - seg_begin, best, 1};
        }
    }
    if (count == 0) return false;
    *out_count = count;
    return true;
}

} // namespace xos::uefi
