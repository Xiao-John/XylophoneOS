// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include <xos/platform.hpp>
#include "bootstrap.hpp"
#include "translation.hpp"

extern "C" {
extern const xos::u8 kernel_start[], rodata_start[], data_start[], bss_end[];
extern const xos::u8 kernel_stack_bottom[], kernel_stack_top[], kernel_end[];
[[noreturn]] void enter_virtual(const xos::boot_info*, const xos::memory_region*, xos::u64, xos::u64,
                                xos::u64, xos::u64);
}

namespace xos {
using namespace arch::translation;
namespace {
// TTBR1 is permanent. TTBR0 aliases it only for the few instructions between
// enabling translation and relocating the PC, VBAR and stack into TTBR1.
table upper, empty_lower, level_one;
// A 64 GiB RAM profile, at most two partial blocks per firmware region,
// 16 fine-grained kernel blocks, one handoff block and bounded device windows.
table directories[max_managed_phys >> 30];
table leaves[2 * max_memory_regions + 32];
u32 leaf_count;
constexpr u64 mmu = 1, dcache = 1ull << 2, icache = 1ull << 12, wxn = 1ull << 19;
constexpr u64 enabled = mmu | dcache | icache | wxn;
constexpr u64 half = 16 | (1ull << 8) | (1ull << 10) | (3ull << 12);
// 48-bit VA, 36-bit PA covers the entire 64 GiB managed budget, including
// the Apple VZ 64-bit PCI aperture. Reject hosts with only 32 physical bits.
static_assert(max_managed_phys <= (1ull << 36));
constexpr u64 tcr = half | (half << 16) | (2ull << 30) | (1ull << 32);

u64* leaf_slot(u64 physical, bool before_mmu) {
    if (physical >= max_managed_phys) return nullptr;
    const usize bank = index(physical, 30);
    level_one.slots[bank] = table_link(directories[bank]);
    u64& parent = directories[bank].slots[index(physical, 21)];
    if (!parent) {
        if (leaf_count == sizeof(leaves) / sizeof(leaves[0])) return nullptr;
        parent = table_link(leaves[leaf_count++]);
    }
    if ((parent & descriptor) != descriptor) return nullptr;
    auto* leaf = reinterpret_cast<table*>((parent & address_mask) | (before_mmu ? 0 : direct));
    return &leaf->slots[index(physical, 12)];
}

bool install(u64 physical, u64 flags, bool before_mmu) {
    auto* slot = leaf_slot(physical, before_mmu);
    if (!slot || *slot) return false;
    *slot = physical | flags;
    return true;
}

bool verified(u64 physical, u64 flags) {
    const u64 va = direct | physical;
    u64 read, write, from_user;
    asm volatile(
        "at s1e1r, %3\n isb\n mrs %0, par_el1\n"
        "at s1e1w, %3\n isb\n mrs %1, par_el1\n"
        "at s1e0r, %3\n isb\n mrs %2, par_el1"
        : "=&r"(read), "=&r"(write), "=&r"(from_user) : "r"(va) : "memory");
    if (!(from_user & 1)) return false;
    if (!flags) return (read & 1) && (write & 1);
    auto* slot = leaf_slot(physical, false);
    return slot && *slot == (physical | flags) && !(read & 1) &&
        (read & address_mask) == physical && ((write & 1) != 0) == ((flags & read_only) != 0);
}
u64 image_flags(u64 p) {
    if (p >= pa(bss_end) && (p - pa(bss_end)) % 20480 == 0) return 0;
    return p < pa(rodata_start) ? rx : p < pa(data_start) ? ro : rw;
}
}

u64 supported_physical_address_limit() { return max_managed_phys; }
void* physical_pointer(u64 physical) { return reinterpret_cast<void*>(direct | physical); }
u64 physical_address(const void* pointer) { return pa(pointer); }

// Observer aliases are reserved in TTBR1 and never coexist with RAM at that
// address. Only the grant lifecycle may map the validated status page.
memory_result map_pci_device_page(u64 va, u64 physical) {
    if (!platform::pci_observer_slot(va) || !platform::pci_mmio_page(physical) ||
        physical_range_overlaps_ram(physical, page_size)) return memory_result::invalid;
    auto* slot = leaf_slot(va & ~direct, false);
    if (!slot || *slot) return memory_result::already_mapped;
    *slot = physical | device | read_only;
    invalidate(va);
    return memory_result::none;
}
memory_result unmap_pci_device_page(u64 va) {
    if (!platform::pci_observer_slot(va))
        return memory_result::invalid;
    auto* slot = leaf_slot(va & ~direct, false);
    if (!slot || !*slot) return memory_result::not_mapped;
    *slot = 0;
    invalidate(va);
    return memory_result::none;
}

namespace arch {
const char* name() { return "aarch64"; }
u64 kernel_address_space() { return pa(&empty_lower); }

[[noreturn]] void halt() {
    asm volatile("msr daifset, #15" ::: "memory");
    for (;;) asm volatile("wfi" ::: "memory");
}

bool bootstrap_verified(const boot_info& info) {
    const u64 start = pa(kernel_start);
    const u64 uart = platform::debug_uart_address();
    u64 el, control, upper_root, lower_root, sp, identity;
    asm volatile("mrs %0, CurrentEL\n mrs %1, sctlr_el1\n mrs %2, ttbr1_el1\n"
                 "mrs %3, ttbr0_el1\n mov %4, sp\n at s1e1r, %6\n isb\n mrs %5, par_el1"
                 : "=&r"(el), "=&r"(control), "=&r"(upper_root), "=&r"(lower_root),
                   "=&r"(sp), "=&r"(identity) : "r"(start) : "memory");
    if (el != 4 || (control & enabled) != enabled || upper_root != pa(&upper) ||
        lower_root != pa(&empty_lower) || !(identity & 1) || sp < (direct | pa(kernel_stack_bottom)) ||
        sp >= (direct | pa(kernel_stack_top)) || (sp & 15) ||
        info.kernel_start != start || info.kernel_end != pa(kernel_end) ||
        !verified(start - page_size, ro) || (uart && !verified(uart, device)) ||
        !verified(0, 0)) return false;
    for (u64 p = start; p < pa(kernel_end); p += page_size)
        if (!verified(p, image_flags(p))) return false;
    return true;
}

bool map_boot_device(u64 physical) {
    if (physical % page_size || physical_range_overlaps_ram(physical, page_size) ||
        !install(physical, device, false)) return false;
    invalidate(direct | physical);
    return true;
}

bool map_boot_ram(const boot_info& info, const memory_region* regions) {
    for (u32 i = 0; i < info.region_count; ++i) {
        const auto& region = regions[i];
        if (region.kind != memory_kind::usable) continue;
        u64 end = region.base + region.length;
        if (end > max_managed_phys) end = max_managed_phys;
        u64 p = region.base > info.kernel_end ? region.base : info.kernel_end;
        if (p >= end) continue;
        p = (p + page_size - 1) & ~(page_size - 1);
        end &= ~(page_size - 1);
        while (p < end) {
            if (!(p % large) && end - p >= large) {
                const usize bank = index(p, 30);
                level_one.slots[bank] = table_link(directories[bank]);
                u64& slot = directories[bank].slots[index(p, 21)];
                if (slot) return false;
                slot = p | (rw & ~descriptor) | block;
                p += large;
            } else {
                if (!install(p, rw, false)) return false;
                p += page_size;
            }
        }
    }
    flush_all();
    return true;
}
} // namespace arch

extern "C" [[noreturn]] void aarch64_bootstrap(const boot_info* info, const memory_region* regions) {
    u64 control, features;
    asm volatile("mrs %0, sctlr_el1\n mrs %1, id_aa64mmfr0_el1" : "=r"(control), "=r"(features));
    const u64 start = pa(kernel_start), boot = start - page_size;
    const u64 uart = platform::debug_uart_address();
    if ((control & (mmu | dcache | icache)) || (features & 15) < 1 || uart % page_size ||
        reinterpret_cast<u64>(info) != boot || reinterpret_cast<u64>(regions) != boot + sizeof(boot_info) ||
        info->version != boot_version || info->firmware != firmware_kind::uefi ||
        info->reserved || info->reserved_low_end != start) arch::halt();
    static_assert(sizeof(boot_info) + max_memory_regions * sizeof(memory_region) <= page_size);
    upper.slots[0] = table_link(level_one);
    if (!install(boot, ro, true) || (uart && !install(uart, device, true))) arch::halt();
    for (u64 p = start; p < pa(kernel_end); p += page_size) {
        const u64 flags = image_flags(p);
        if (flags && !install(p, flags, true)) arch::halt();
    }
    enter_virtual(info, regions, pa(&upper), pa(&empty_lower), control | enabled, tcr);
}
} // namespace xos
