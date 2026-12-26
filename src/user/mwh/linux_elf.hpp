// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#pragma once
#include <xos/abi_types.hpp>
namespace xos::mwh {
struct elf_header {
    u8 ident[16];
    u16 type, machine;
    u32 version;
    u64 entry, phoff, shoff;
    u32 flags;
    u16 ehsize, phentsize, phnum, shentsize, shnum, shstrndx;
};
struct program_header {
    u32 type, flags;
    u64 offset, address, physical, file_bytes, memory_bytes, alignment;
};
static_assert(sizeof(elf_header) == 64 && sizeof(program_header) == 56);
struct image_plan {
    u64 entry, phdr, base;
    u16 phnum;
    u32 count;
    program_header loads[16];
    char interpreter[256];
};
using read_function = bool (*)(void *, u64, void *, u32);
bool inspect_image(read_function read, void *context, u64 size, u64 base, image_plan &output);
} // namespace xos::mwh
