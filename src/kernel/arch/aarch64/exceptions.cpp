// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include <xos/format.hpp>
#include "bootstrap.hpp"
#include "frame.hpp"

extern "C" {
extern const xos::u8 rodata_start[], bss_end[];
void probe_store(xos::u64);
void probe_branch(xos::u64);
void probe_recover();
}

namespace xos::arch {
namespace {
struct expected_abort {
    const char* name;
    u64 address, pc, syndrome;
};
expected_abort expected;
alignas(16) u32 nx_target = 0xd65f03c0; // RET if the NX test unexpectedly executes.

void describe(const interrupt_frame& frame) {
    format::text(" origin="); format::decimal(frame.origin);
    format::text(" esr="); format::hex(frame.syndrome);
    format::text(" far="); format::hex(frame.far);
    format::text(" elr="); format::hex(frame.instruction);
    format::text("\r\n");
}

bool probe(const char* name, u64 address, bool execute, u64 syndrome) {
    expected = {name, address, execute ? address : reinterpret_cast<u64>(&probe_store), syndrome};
    asm volatile("" ::: "memory");
    if (execute) probe_branch(address);
    else probe_store(address);
    asm volatile("" ::: "memory");
    return expected.name == nullptr;
}
}

bool protection_probes() {
    return probe("ro_write", reinterpret_cast<u64>(rodata_start), false, (0x25ull << 26) | 0x4f) &&
           probe("nx_fetch", reinterpret_cast<u64>(&nx_target), true, (0x21ull << 26) | 0x0f) &&
           probe("stack_guard", reinterpret_cast<u64>(bss_end), false, (0x25ull << 26) | 0x47);
}

extern "C" void* arm_exception(interrupt_frame* frame) {
    // Recover only a single explicitly armed instruction and its exact fault.
    if (frame->origin == 4 && expected.name && frame->far == expected.address &&
        frame->instruction == expected.pc && (frame->syndrome & 0xfc00007f) == expected.syndrome) {
        format::text("[arm] probe="); format::text(expected.name);
        describe(*frame);
        expected = {};
        frame->instruction = reinterpret_cast<u64>(&probe_recover);
        return frame;
    }
    format::text("[panic] arm_exception");
    describe(*frame);
    halt();
}
} // namespace xos::arch
