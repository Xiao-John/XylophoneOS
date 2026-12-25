// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#pragma once
#include <xos/boot_info.hpp>
#include "elf_loader.hpp"
#include "uefi_types.hpp"

namespace xos::uefi::arch_x86_64 {

inline constexpr u16 elf_machine = 62;
inline constexpr u64 kernel_virtual_bias = 0;
inline constexpr u64 kernel_limit = 0x40000000ull;
inline constexpr u64 kernel_expected_entry = 0x100000ull;

struct low_boot_block {
    u64 base_physical;
    u64 page_count;
    u64 pml4_physical;
    u64 pdpt_physical;
    u64 pd_physical;
    u64 boot_data_physical;
    u64 trampoline_physical;
    u64 pt_base_physical;
    u32 pt_count;
    u64 low_map_bytes;
};

// Allocate page tables, boot_info/regions page, and CR3-switch trampoline in
// low RAM (< 0x90000) so the kernel's bootstrap table() (< 0x100000) and
// prepare_ap_trampoline() invariants match the BIOS path identically.
inline bool allocate_low_boot_block(efi_boot_services* bs, u64 kernel_end, low_boot_block* out) {
    if (!bs || !out || kernel_end <= kernel_expected_entry) return false;
    const u64 low_map_bytes = (kernel_end + 0x1fffffull) & ~0x1fffffull;
    const u32 pt_count = static_cast<u32>(low_map_bytes / 0x200000ull);
    if (pt_count == 0 || pt_count > 64) return false;

    const u64 total_pages = 5ull + pt_count;
    efi_physical_address addr = 0x8f000ull;
    if (efi_failed(bs->allocate_pages(allocate_max_address, efi_loader_data, total_pages, &addr))) {
        return false;
    }
    if (addr < 0x10000ull || addr + total_pages * 4096ull > 0x90000ull) {
        return false;
    }
    zero_bytes(reinterpret_cast<void*>(addr), total_pages * 4096ull);

    out->base_physical = addr;
    out->page_count = total_pages;
    out->pml4_physical = addr + 0 * 4096ull;
    out->pdpt_physical = addr + 1 * 4096ull;
    out->pd_physical = addr + 2 * 4096ull;
    out->boot_data_physical = addr + 3 * 4096ull;
    out->trampoline_physical = addr + 4 * 4096ull;
    out->pt_base_physical = addr + 5 * 4096ull;
    out->pt_count = pt_count;
    out->low_map_bytes = low_map_bytes;
    return true;
}

inline void build_initial_page_tables(const low_boot_block& blk, const loaded_kernel& kernel) {
    constexpr u64 present = 1ull << 0;
    constexpr u64 writable = 1ull << 1;
    constexpr u64 no_execute = 1ull << 63;

    auto* pml4 = reinterpret_cast<u64*>(blk.pml4_physical);
    auto* pdpt = reinterpret_cast<u64*>(blk.pdpt_physical);
    auto* pd = reinterpret_cast<u64*>(blk.pd_physical);

    pml4[0] = blk.pdpt_physical | present | writable;
    pdpt[0] = blk.pd_physical | present | writable;
    for (u32 i = 0; i < blk.pt_count; ++i) {
        pd[i] = (blk.pt_base_physical + u64{i} * 4096ull) | present | writable;
    }

    auto* leaves = reinterpret_cast<u64*>(blk.pt_base_physical);
    const u64 total_pages = blk.low_map_bytes / 4096ull;
    for (u64 page = 0; page < total_pages; ++page) {
        const u64 phys = page * 4096ull;
        if (phys == 0) {
            leaves[page] = 0; // guard null page
            continue;
        }
        if (phys == blk.trampoline_physical) {
            leaves[page] = phys | present; // RX, supervisor-only
            continue;
        }
        u64 entry = phys | present | writable | no_execute; // default RW+NX
        for (u32 s = 0; s < kernel.segment_count; ++s) {
            const auto& seg = kernel.segments[s];
            if (phys >= seg.begin && phys < seg.end) {
                if (seg.flags & pf_x) {
                    entry = phys | present; // RX
                } else if (seg.flags & pf_w) {
                    entry = phys | present | writable | no_execute; // RW+NX
                } else {
                    entry = phys | present | no_execute; // R+NX
                }
                break;
            }
        }
        leaves[page] = entry;
    }
}

// Machine code trampoline copied into blk.trampoline_physical (identity-mapped RX):
// SysV AMD64 arguments:
//   rdi = boot_info_ptr
//   rsi = regions_ptr
//   rdx = new_cr3
//   rcx = kernel_entry
// Sets EFER.NXE and CR0.WP, switches CR3, and jumps to kernel_entry(rdi, rsi).
inline void install_and_enter_kernel(const low_boot_block& blk, u64 boot_info_ptr,
                                     u64 regions_ptr, u64 kernel_entry) {
    static constexpr u8 trampoline_code[] = {
        0xfa,                               // cli
        0xfc,                               // cld
        0x49, 0x89, 0xf8,                   // mov r8, rdi   (save boot_info)
        0x49, 0x89, 0xf1,                   // mov r9, rsi   (save regions)
        0x49, 0x89, 0xd2,                   // mov r10, rdx  (save new_cr3)
        0x49, 0x89, 0xcb,                   // mov r11, rcx  (save kernel_entry)
        // Enable EFER.NXE (bit 11)
        0xb9, 0x80, 0x00, 0x00, 0xc0,       // mov ecx, 0xc0000080
        0x0f, 0x32,                         // rdmsr
        0x0d, 0x00, 0x08, 0x00, 0x00,       // or eax, 0x800
        0x0f, 0x30,                         // wrmsr
        // Enable CR0.WP (bit 16)
        0x0f, 0x20, 0xc0,                   // mov rax, cr0
        0x48, 0x0d, 0x00, 0x00, 0x01, 0x00, // or rax, 0x10000
        0x0f, 0x22, 0xc0,                   // mov cr0, rax
        // Switch CR3 to clean W^X bootstrap tables
        0x4c, 0x89, 0xd0,                   // mov rax, r10
        0x0f, 0x22, 0xd8,                   // mov cr3, rax
        // Restore SysV AMD64 args and jump to kernel_entry
        0x4c, 0x89, 0xc7,                   // mov rdi, r8
        0x4c, 0x89, 0xce,                   // mov rsi, r9
        0x41, 0xff, 0xe3,                   // jmp r11
    };

    copy_bytes(reinterpret_cast<void*>(blk.trampoline_physical), trampoline_code,
               sizeof(trampoline_code));

    using trampoline_fn = void (*)(u64, u64, u64, u64);
    auto fn = reinterpret_cast<trampoline_fn>(blk.trampoline_physical);
    fn(boot_info_ptr, regions_ptr, blk.pml4_physical, kernel_entry);
    for (;;) {
        __asm__ volatile("cli; hlt");
    }
}

} // namespace xos::uefi::arch_x86_64
