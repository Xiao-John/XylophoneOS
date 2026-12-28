// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include <xos/abi_types.hpp>
extern "C" void provoke_user_fault(xos::u32 kind) {
    if (kind == 1) {
        asm volatile("str wzr, [%0]" :: "r"(&provoke_user_fault) : "memory");
    } else if (kind == 2) {
        alignas(16) xos::u32 data[] = {0xd65f03c0};
        asm volatile("blr %0" :: "r"(data) : "x30", "memory");
    } else if (kind == 3) {
        asm volatile("fmov d0, #1.0\n fadd d0, d0, d0\n brk #3" ::: "v0");
    } else {
        asm volatile("ldr xzr, [%0]" :: "r"(xos::u64{0}) : "memory");
    }
}
