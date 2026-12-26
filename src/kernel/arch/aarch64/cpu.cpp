// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include <xos/clock.hpp>
#include <xos/platform.hpp>
#include "cpu.hpp"

extern "C" xos::u8 kernel_stack_top[];
namespace xos::arch {
namespace {
bool held;
u64 frequency, interval, next;
}
void kernel_gate_enter() {
    u64 mask;
    asm volatile("mrs %0, daif" : "=r"(mask) :: "memory");
    if (held || !(mask & 128)) halt();
    held = true;
}
void kernel_gate_leave() {
    if (!held) halt();
    held = false;
    asm volatile("" ::: "memory");
}
u64 scheduler_idle_stack() { return reinterpret_cast<u64>(kernel_stack_top); }
void wait_for_interrupt() {
    kernel_gate_leave();
    // A masked pending physical interrupt wakes WFI. Unmask briefly to
    // deliver it before reacquiring the single-CPU gate.
    asm volatile("dsb sy\n wfi\n msr daifclr, #2\n isb\n msr daifset, #2" ::: "memory");
    kernel_gate_enter();
}
bool request_reschedule(u32 cpu) {
    if (cpu) return false;
    asm volatile("sev" ::: "memory");
    return true;
}
u64 execution_counter() {
    u64 value;
    asm volatile("isb\n mrs %0, cntvct_el0" : "=r"(value) :: "memory");
    return value;
}
bool execution_clock_ready() { return frequency != 0; }
bool execution_clock_init() {
    u64 rate;
    asm volatile("mrs %0, cntfrq_el0" : "=r"(rate));
    if (!rate || rate > 0xffffffff || (frequency && rate != frequency)) return false;
    frequency = rate;
    return true;
}
u64 execution_time_ns(u64 cycles) {
    constexpr u64 billion = 1000000000;
    if (!frequency) return 0;
    const auto seconds = cycles / frequency;
    const auto fraction = (cycles % frequency) * billion / frequency;
    if (seconds > (~u64{0} - fraction) / billion) return ~u64{0};
    return seconds * billion + fraction;
}
u64 execution_resolution_ns() { return frequency ? (1000000000 + frequency - 1) / frequency : 0; }
bool start_timer() {
    if (!execution_clock_init()) return false;
    interval = frequency * clock::resolution_ns / 1000000000;
    if (!interval || interval * 1000000000 != frequency * clock::resolution_ns) return false;
    next = execution_counter() + interval;
    asm volatile("msr cntv_cval_el0, %0\n msr cntv_ctl_el0, %1\n isb"
                 :: "r"(next), "r"(u64{1}) : "memory");
    return true;
}
void reload_timer() {
    next += interval;
    asm volatile("msr cntv_cval_el0, %0\n isb" :: "r"(next) : "memory");
}
}
