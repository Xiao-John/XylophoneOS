// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include "boot_device_map.hpp"
#include <xos/memory.hpp>
namespace xos::arch {
namespace {
alignas(4096) u64 boot_device_leaf[512]{};
bool installed;
constexpr u64 window = 0x31fff000, address_mask = 0x000ffffffffff000ull;
u64* table(u64 value) {
    const u64 physical = value & address_mask;
    return physical < 0x100000 ? reinterpret_cast<u64*>(physical)
                             : static_cast<u64*>(physical_pointer(physical));
}
}
void* map_boot_device_page(u64 physical, const boot_info& info, const memory_region* regions) {
    if (installed || !regions || !info.region_count || info.region_count > max_memory_regions ||
        physical < 0x100000 || physical > dma32_physical_limit - page_size || (physical & 4095)) return nullptr;
    // memory_init has not copied the map yet: use only the already-validated
    // normalized boot regions, never an unchecked firmware-table pointer.
    for (u32 i = 0; i < info.region_count; ++i) {
        const auto& region = regions[i];
        if (region.length > ~u64{0} - region.base) return nullptr;
        if (region.kind != memory_kind::reserved && physical < region.base + region.length &&
            region.base < physical + page_size) return nullptr;
    }
    u64 cr3;
    __asm__ volatile("mov %%cr3, %0" : "=r"(cr3));
    auto* pml4 = table(cr3);
    if ((pml4[0] & 5) != 1) return nullptr;
    auto* pdpt = table(pml4[0]);
    if ((pdpt[0] & 0x85) != 1) return nullptr;
    auto* pd = table(pdpt[0]);
    if (pd[(window >> 21) & 511]) return nullptr;
    for (auto& entry : boot_device_leaf) entry = 0;
    boot_device_leaf[(window >> 12) & 511] = physical | 3 | (1 << 3) | (1 << 4) | (u64{1} << 63);
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    pd[(window >> 21) & 511] = physical_address(boot_device_leaf) | 3;
    __asm__ volatile("invlpg (%0)" : : "r"(window) : "memory");
    installed = true;
    return reinterpret_cast<void*>(window);
}
}
