// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include <cassert>
#include <cstdio>
#include "frame.hpp"

namespace xos::arch {
// Substitute only the already trusted CPU identifier and stack reservation.
alignas(16) u8 stacks[4][16384];
u32 cpu = 0;
u32 lookups = 0;
u64 scheduler_idle_stack() {
    ++lookups;
    return reinterpret_cast<u64>(stacks[cpu] + sizeof(stacks[cpu]));
}
}

#include "dispatch_stack.inc"

int main() {
    using namespace xos;
    using namespace xos::arch;
    for (cpu = 0; cpu < 4; ++cpu) {
        const u64 top = reinterpret_cast<u64>(stacks[cpu] + sizeof(stacks[cpu]));
        for (u64 vector = 0; vector < 256; ++vector) {
            interrupt_frame user{};
            user.vector = vector;
            user.cs = 0x2b;
            user.ss = 0x33;
            user.rsp = ~u64{0}; // Neither user RSP nor a user segment chooses the CPU.
            const auto count = lookups;
            const bool ist = vector == 2 || vector == 8;
            assert(interrupt_dispatch_stack(&user) == (ist ? reinterpret_cast<u64>(&user) : top));
            assert(lookups == count + (ist ? 0 : 1));
            interrupt_frame nested{};
            nested.vector = vector;
            nested.cs = 0x08;
            assert(interrupt_dispatch_stack(&nested) == reinterpret_cast<u64>(&nested));
            assert(lookups == count + (ist ? 0 : 1));
        }
    }
    std::puts("PASS x86 dispatch stacks: 4 CPUs, 256 vectors, user/kernel entries, IST preservation");
}
