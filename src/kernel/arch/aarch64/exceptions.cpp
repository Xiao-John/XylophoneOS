// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include <xos/format.hpp>
#include "bootstrap.hpp"
#include "frame.hpp"
#include "cpu.hpp"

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
    const bool user = frame->origin == 8 || frame->origin == 9;
    const bool irq = frame->origin == 5 || frame->origin == 9;
    if (user || irq) {
        kernel_gate_enter();
        cpu_interrupt_enter(frame);
        void* result = frame;
        if (irq) {
            const u32 token = platform::acknowledge_interrupt();
            const u32 id = token & 1023;
            if (id == local_timer_vector) {
                frame->vector = id;
                reload_timer();
                platform::complete_interrupt(token);
                result = timer_entry(frame);
            } else if (id == reschedule_vector && online_cpu_count() > 1) {
                platform::complete_interrupt(token);
                result = reschedule_entry(frame);
            } else if (id < 1020) {
                if (id < 256) platform::irq_mask(static_cast<u8>(id));
                platform::complete_interrupt(token);
                format::text("[panic] unexpected interrupt=");
                format::decimal(id);
                halt();
            }
        } else if (defer_user_dispatch()) {
            // Another CPU owns a multi-step VM update. Retry the original
            // instruction after publication. SVC alone advances ELR on entry.
            if ((frame->syndrome >> 26) == 0x15) frame->instruction -= 4;
            result = reschedule_entry(frame);
        } else if (!cpu_dispatch_allowed()) {
            result = reschedule_entry(frame);
        } else if ((frame->syndrome >> 26) == 0x15 && !(frame->syndrome & 0xffff)) {
            // SVC #0. Preserve the original first argument separately, then
            // reuse the ABI result slot as the shared dispatch selector.
            frame->result = frame->gpr[5]; // x8
            result = syscall_entry(frame);
        } else {
            const u64 ec = frame->syndrome >> 26;
            const u64 fault = frame->syndrome & 63;
            // Normalize only translation and permission aborts from EL0.
            // Other kinds (alignment, external abort, invalid FAR) are fatal
            // to the caller and must never be retried as a demand fault.
            const bool memory = (ec == 0x20 || ec == 0x24) && !(frame->syndrome & (1u << 10)) &&
                                ((fault >= 4 && fault <= 7) || (fault >= 12 && fault <= 15));
            if (memory) {
                frame->vector = 14;
                frame->error = 4 | (fault >= 12 ? 1u : 0u) |
                    (ec == 0x20 ? 16u : (frame->syndrome & 64) ? 2u : 0u);
            } else {
                frame->vector = ec == 0 ? 6 : 13;
            }
            result = user_fault(frame);
        }
        auto* returned = static_cast<interrupt_frame*>(result);
        if (user) {
            if (!cpu_dispatch_allowed()) returned = static_cast<interrupt_frame*>(reschedule_entry(returned));
            returned = static_cast<interrupt_frame*>(validate_user_return(returned));
        }
        cpu_interrupt_leave(returned);
        kernel_gate_leave();
        return returned;
    }
    format::text("[panic] arm_exception");
    describe(*frame);
    halt();
}
} // namespace xos::arch
