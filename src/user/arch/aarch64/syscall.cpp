// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include <xos/sdk.hpp>
#include <xos/elf.hpp>

namespace xos::sdk {
u16 target_elf_machine() { return elf::machine_aarch64; }
i64 syscall(u64 number, u64 first, u64 second, u64 third) {
    register u64 x0 asm("x0") = first;
    register u64 x1 asm("x1") = second;
    register u64 x2 asm("x2") = third;
    register u64 x8 asm("x8") = number;
    asm volatile("svc #0" : "+r"(x0) : "r"(x1), "r"(x2), "r"(x8) : "memory", "cc");
    return static_cast<i64>(x0);
}
[[noreturn]] void exit(i32 code) {
    (void)syscall(2, static_cast<u64>(static_cast<i64>(code)));
    __builtin_trap();
}
}
