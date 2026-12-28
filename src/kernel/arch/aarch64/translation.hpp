// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#pragma once
#include <xos/memory.hpp>

namespace xos::arch::translation {
inline constexpr u64 direct = 0xffff000000000000ull;
inline constexpr u64 address_mask = 0x0000fffffffff000ull;
inline constexpr u64 valid = 1, block = 1, descriptor = 3;
inline constexpr u64 access = 1ull << 10, inner = 3ull << 8;
inline constexpr u64 user = 1ull << 6, read_only = 1ull << 7;
inline constexpr u64 pxn = 1ull << 53, uxn = 1ull << 54;
inline constexpr u64 normal = descriptor | access | inner;
inline constexpr u64 rx = normal | uxn | read_only;
inline constexpr u64 ro = rx | pxn;
inline constexpr u64 rw = normal | pxn | uxn;
inline constexpr u64 device = descriptor | access | (1ull << 2) | pxn | uxn;
inline constexpr u64 large = 2ull << 20;
struct alignas(page_size) table { u64 slots[512]; };
inline u64 pa(const void* pointer) { return reinterpret_cast<u64>(pointer) & ~direct; }
inline usize index(u64 va, u32 shift) { return (va >> shift) & 511; }
inline u64 table_link(const table& child) { return pa(&child) | descriptor; }
inline void flush_all() {
    asm volatile("dsb ishst\n tlbi vmalle1is\n dsb ish\n isb" ::: "memory");
}
inline void invalidate(u64 address) {
    asm volatile("dsb ishst\n tlbi vaae1is, %0\n dsb ish\n isb"
                 :: "r"((address & ~direct) >> 12) : "memory");
}
inline void sync_code(u64 physical) {
    u64 ctr;
    asm volatile("mrs %0, ctr_el0" : "=r"(ctr));
    const u64 line = 4ull << ((ctr >> 16) & 15);
    for (u64 p = physical; p < physical + page_size; p += line)
        asm volatile("dc cvau, %0" :: "r"(direct + p) : "memory");
    asm volatile("dsb ish\n ic ialluis\n dsb ish\n isb" ::: "memory");
}
} // namespace xos::arch::translation
