// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#pragma once
#include <xos/boot_info.hpp>
#include "elf_loader.hpp"
#if XOS_APPLE_VZ
#include "apple_vz.hpp"
#endif

namespace xos::uefi::arch_aarch64 {
// The handoff page sits immediately below the profile-specific physical image.
inline constexpr u16 elf_machine = 183;
#if XOS_APPLE_VZ
inline constexpr u64 kernel_expected_entry = 0x72000000;
#else
inline constexpr u64 kernel_expected_entry = 0x42000000;
#endif
inline constexpr u64 kernel_limit = kernel_expected_entry + 0x2000000;
inline constexpr u64 kernel_virtual_bias = 0xffff000000000000ull;
inline constexpr u64 handoff_address = kernel_expected_entry - 4096;

#if XOS_APPLE_VZ
using boot_data_page = apple_vz::handoff;
#else
struct boot_data_page {
    boot_info header;
    memory_region regions[max_memory_regions];
};
#endif
static_assert(sizeof(boot_data_page) <= 4096);
static_assert(__builtin_offsetof(boot_data_page, regions) == sizeof(boot_info));

inline bool at_el1() {
    u64 level;
    asm volatile("mrs %0, CurrentEL" : "=r"(level));
    return level == 4;
}

inline boot_data_page* allocate_handoff(efi_boot_services* bs) {
    efi_physical_address address = handoff_address;
    if (efi_failed(bs->allocate_pages(allocate_address, efi_loader_data, 1, &address)) ||
        address != handoff_address) return nullptr;
    zero_bytes(reinterpret_cast<void*>(address), 4096);
    return reinterpret_cast<boot_data_page*>(address);
}

// Both firmware profiles run identity mapped at EL1. After ExitBootServices, clean and
// invalidate every line that kernel_entry will read or rewrite uncached.
// The final transition uses only registers, never the firmware stack.
[[noreturn]] inline void install_and_enter_kernel(const loaded_kernel& kernel) {
    const u64 end = kernel.kernel_end;
    const u64 entry = kernel.entry;
    u64 ctr;
    asm volatile("msr daifset, #0xf\n"
                 "mrs %0, ctr_el0" : "=r"(ctr) :: "memory");
    const u64 line_bytes = 4ull << ((ctr >> 16) & 15);
    for (u64 p = handoff_address; p < end; p += line_bytes)
        asm volatile("dc civac, %0" :: "r"(p) : "memory");
    asm volatile(
        "dsb sy\n"
        "ic iallu\n"
        "dsb sy\n"
        "isb\n"
        "mov x0, %[header]\n"
        "add x1, x0, %[stride]\n"
        "mrs x9, sctlr_el1\n"
        "bic x9, x9, #1\n"       // M
        "bic x9, x9, #(1 << 2)\n"  // C
        "bic x9, x9, #(1 << 12)\n" // I
        "msr sctlr_el1, x9\n"
        "isb\n"
        "br %[entry]\n"
        :: [header] "r"(handoff_address), [stride] "I"(sizeof(boot_info)), [entry] "r"(entry)
        : "x0", "x1", "x9", "memory");
    __builtin_unreachable();
}
} // namespace xos::uefi::arch_aarch64
