// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#pragma once
#include <xos/memory.hpp>

namespace xos::arch {
// Four-level paging profile. Upper-half entry 256 is shared supervisor-only;
// at most 64 GiB of firmware usable RAM is mapped, never a rounded RAM hole.
inline constexpr u64 ram_direct_base = 0xffff800000000000ull;
class direct_map_tables {
    static constexpr u64 p = 1, rw = 2, ps = 128, nx = u64{1} << 63;
    static constexpr u64 large_page = 2ull << 20;
    static constexpr u32 directories = max_managed_phys >> 30;
    static constexpr u32 edge_limit = max_memory_regions * 2 + 2;
public:
    alignas(4096) u64 pdpt[512]{};
    alignas(4096) u64 pd[directories][512]{};
    alignas(4096) u64 edges[edge_limit][512]{};
    u32 edge_count = 0;
    // Each normalized usable interval needs at most two partial 2 MiB leaves.
    // Intermediate tables are kernel image BSS, reserved by memory_init.
    bool build(const memory_region* regions, u32 count, u64 limit,
               u64 (*to_physical)(const void*), u64 readonly_begin = 0, u64 readonly_end = 0) {
        if (!regions || count > max_memory_regions || !limit || limit > max_managed_phys ||
            (limit & (page_size - 1)) || (readonly_begin % page_size) ||
            (readonly_end % page_size) || readonly_end < readonly_begin) return false;
        for (auto& entry : pdpt) entry = 0;
        for (auto& directory : pd) for (auto& entry : directory) entry = 0;
        for (auto& edge : edges) for (auto& entry : edge) entry = 0;
        edge_count = 0;
        for (u32 i = 0; i < count; ++i) {
            const auto& region = regions[i];
            if (region.kind != memory_kind::usable) continue;
            if (region.length > ~u64{0} - region.base) return false;
            u64 end = region.base + region.length;
            if (end > limit) end = limit;
            end &= ~(page_size - 1);
            if (region.base >= end) continue;
            u64 address = (region.base + page_size - 1) & ~(page_size - 1);
            while (address < end) {
                const u32 directory = static_cast<u32>(address >> 30);
                const u32 index = static_cast<u32>((address >> 21) & 511);
                if (!pdpt[directory]) pdpt[directory] = to_physical(pd[directory]) | p | rw | nx;
                u64& entry = pd[directory][index];
                const bool read_only = address >= readonly_begin && address < readonly_end;
                const bool uniform = read_only ? readonly_end - address >= large_page
                    : address >= readonly_end || readonly_begin >= address + large_page;
                if (!(address & (large_page - 1)) && end - address >= large_page && uniform) {
                    if (entry) return false; // malformed overlapping normalized input
                    entry = address | p | (read_only ? 0 : rw) | ps | nx;
                    address += large_page;
                    continue;
                }
                u64* leaf = nullptr;
                if (!entry) {
                    if (edge_count == edge_limit) return false;
                    leaf = edges[edge_count++]; entry = to_physical(leaf) | p | rw | nx;
                } else {
                    if (entry & ps) return false;
                    for (u32 j = 0; j < edge_count; ++j)
                        if ((entry & 0x000ffffffffff000ull) == to_physical(edges[j])) { leaf = edges[j]; break; }
                    if (!leaf) return false;
                }
                const u64 next = (address & ~(large_page - 1)) + large_page;
                const u64 stop = end < next ? end : next;
                while (address < stop) {
                    auto& value = leaf[(address >> 12) & 511];
                    if (value) return false;
                    value = address | p | ((address >= readonly_begin && address < readonly_end) ? 0 : rw) | nx;
                    address += page_size;
                }
            }
        }
        return true;
    }
};
}
