// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#pragma once
#include <xos/types.hpp>
#include "uefi_types.hpp"

namespace xos::uefi {

struct elf64_header {
    u8 ident[16];
    u16 type;
    u16 machine;
    u32 version;
    u64 entry;
    u64 phoff;
    u64 shoff;
    u32 flags;
    u16 ehsize;
    u16 phentsize;
    u16 phnum;
    u16 shentsize;
    u16 shnum;
    u16 shstrndx;
};

struct elf64_program_header {
    u32 type;
    u32 flags;
    u64 offset;
    u64 vaddr;
    u64 paddr;
    u64 filesz;
    u64 memsz;
    u64 align;
};

inline constexpr u32 pt_load = 1;
inline constexpr u32 pf_x = 1;
inline constexpr u32 pf_w = 2;
inline constexpr u32 pf_r = 4;

inline constexpr u32 max_kernel_segments = 8;

struct kernel_segment {
    u64 begin;
    u64 end;
    u32 flags;
};

struct loaded_kernel {
    u64 entry;
    u64 kernel_start;
    u64 kernel_end;
    u32 segment_count;
    kernel_segment segments[max_kernel_segments];
};

inline u64 align_down_4k(u64 value) { return value & ~4095ull; }
inline u64 align_up_4k(u64 value) { return (value + 4095ull) & ~4095ull; }

inline void zero_bytes(void* dest, u64 count) {
    auto* dst = static_cast<u8*>(dest);
    for (u64 i = 0; i < count; ++i) dst[i] = 0;
}

inline void copy_bytes(void* dest, const void* src, u64 count) {
    auto* dst = static_cast<u8*>(dest);
    const auto* s = static_cast<const u8*>(src);
    for (u64 i = 0; i < count; ++i) dst[i] = s[i];
}

// Validate an ET_EXEC ELF64 image for the target machine, allocate its physical
// span via UEFI AllocatePages(AllocateAddress), and load all PT_LOAD segments.
inline bool load_kernel_elf(efi_boot_services* bs, const u8* file_bytes, u64 file_size,
                            u16 expected_machine, u64 expected_entry, u64 limit_exclusive,
                            loaded_kernel* out, u64 virtual_bias = 0) {
    if (!bs || !file_bytes || !out || file_size < sizeof(elf64_header) ||
        reinterpret_cast<u64>(file_bytes) % alignof(elf64_header) ||
        expected_entry % 4096 || limit_exclusive % 4096 || expected_entry >= limit_exclusive)
        return false;
    const auto* eh = reinterpret_cast<const elf64_header*>(file_bytes);
    // ARM kernels execute in TTBR1. The old identity profile remains a
    // valid rescue image; each individual ELF must use one consistent bias.
    const u64 bias = eh->entry == expected_entry ? 0 : virtual_bias;
    if (bias > ~u64{0} - limit_exclusive || bias % 4096) return false;
    if (eh->ident[0] != 0x7fu || eh->ident[1] != 'E' || eh->ident[2] != 'L' || eh->ident[3] != 'F' ||
        eh->ident[4] != 2 || eh->ident[5] != 1 || eh->ident[6] != 1 ||
        eh->type != 2 || eh->machine != expected_machine || eh->version != 1 ||
        eh->entry != expected_entry + bias || eh->ehsize != sizeof(elf64_header) ||
        eh->phoff < sizeof(elf64_header) || eh->phoff % alignof(elf64_program_header) ||
        eh->phentsize != sizeof(elf64_program_header) ||
        eh->phnum == 0 || eh->phnum > 32) {
        return false;
    }
    const u64 ph_bytes = u64{eh->phnum} * sizeof(elf64_program_header);
    if (eh->phoff > file_size || ph_bytes > file_size - eh->phoff) return false;

    const auto* phdrs = reinterpret_cast<const elf64_program_header*>(file_bytes + eh->phoff);
    u64 min_addr = ~u64{0};
    u64 max_addr = 0;
    u32 seg_count = 0;
    bool entry_covered = false;

    for (u16 i = 0; i < eh->phnum; ++i) {
        const auto& ph = phdrs[i];
        if (ph.type != pt_load) continue;
        if (ph.filesz > ph.memsz) return false;
        if (ph.memsz == 0) continue;
        if (ph.offset > file_size || ph.filesz > file_size - ph.offset) return false;
        if (ph.paddr >= limit_exclusive || ph.vaddr != ph.paddr + bias) return false;
        if (ph.align > 1 && ((ph.align & (ph.align - 1)) ||
                             ph.offset % ph.align != ph.vaddr % ph.align)) return false;
        if (ph.paddr < expected_entry || ph.paddr >= limit_exclusive ||
            ph.memsz > limit_exclusive - ph.paddr) return false;
        if ((ph.flags & (pf_w | pf_x)) == (pf_w | pf_x)) return false; // W^X

        const u64 seg_begin = align_down_4k(ph.paddr);
        const u64 seg_end = align_up_4k(ph.paddr + ph.memsz);
        if (seg_begin < min_addr) min_addr = seg_begin;
        if (seg_end > max_addr) max_addr = seg_end;
        if (seg_count == max_kernel_segments) return false;
        for (u32 j = 0; j < seg_count; ++j) {
            if (seg_begin < out->segments[j].end && out->segments[j].begin < seg_end) {
                return false;
            }
        }
        out->segments[seg_count++] = {seg_begin, seg_end, ph.flags};
        if ((ph.flags & pf_x) && eh->entry >= ph.vaddr && eh->entry < ph.vaddr + ph.filesz) {
            entry_covered = true;
        }
    }
    if (seg_count == 0 || !entry_covered || min_addr != expected_entry || max_addr <= min_addr) {
        return false;
    }

    efi_physical_address alloc_addr = min_addr;
    const u64 pages = (max_addr - min_addr) / 4096ull;
    if (efi_failed(bs->allocate_pages(allocate_address, efi_loader_data, pages, &alloc_addr))) {
        return false;
    }
    zero_bytes(reinterpret_cast<void*>(min_addr), max_addr - min_addr);

    for (u16 i = 0; i < eh->phnum; ++i) {
        const auto& ph = phdrs[i];
        if (ph.type != pt_load || ph.filesz == 0) continue;
        copy_bytes(reinterpret_cast<void*>(ph.paddr), file_bytes + ph.offset, ph.filesz);
    }

    out->entry = expected_entry;
    out->kernel_start = min_addr;
    out->kernel_end = max_addr;
    out->segment_count = seg_count;
    return true;
}

} // namespace xos::uefi
