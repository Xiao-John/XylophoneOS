// SPDX-License-Identifier: LicenseRef-MITNC-1.0
// Ordinary EL0 code. An IRQ can arrive at either indirect branch target,
// before its first instruction consumes PSTATE.BTYPE.
#include <xos/thread_core.hpp>

extern "C" int xos_user_main(const xos::startup_info*) {
    using namespace xos;
    constexpr u64 batch = 65536;
    const u64 start = thread::clock();
    do {
        u64 remaining = batch, visits = 0;
        asm volatile("adr x9, 2f\n"
                     "adr x10, 3f\n"
                     "1: blr x9\n"
                     "subs %0, %0, #1\n"
                     "b.ne 1b\n"
                     "b 4f\n"
                     "2: br x10\n"
                     "3: add %1, %1, #1\n"
                     "ret\n"
                     "4:\n"
                     : "+&r"(remaining), "+&r"(visits) :: "x9", "x10", "x30", "cc");
        if (visits != batch) return 1;
    } while (thread::clock() - start < 64 * thread_tick_ns);
    sdk::print("ARM_INDIRECT_PASS blr=ok br=ok ticks>=64\n");
    return 0;
}
