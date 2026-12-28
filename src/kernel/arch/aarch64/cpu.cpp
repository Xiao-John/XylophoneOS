// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include <xos/clock.hpp>
#include <xos/platform.hpp>
#include "cpu.hpp"
#include "translation.hpp"

extern "C" xos::u8 kernel_stack_top[];
namespace xos::arch {
namespace {
// Runtime objects use one gate with IRQs masked. User threads
// run concurrently after their per-CPU frame and address space are selected.
alignas(128) u32 gate;
alignas(128) u32 online = 1;
bool held[cpu_capacity];
// A peer waiting for the gate has saved its EL0 registers and cannot
// resume or change TTBR0 until the current owner releases the gate.
u32 at_gate;
u64 frequency, interval, deadlines[cpu_capacity];
}
u32 online_cpu_mask() { return __atomic_load_n(&online, __ATOMIC_ACQUIRE); }
void publish_cpu(u32 cpu) { __atomic_fetch_or(&online, 1u << cpu, __ATOMIC_RELEASE); }
void kernel_gate_enter() {
    u64 mask;
    asm volatile("mrs %0, daif" : "=r"(mask) :: "memory");
    auto& local = held[current_cpu_id()];
    if (local || !(mask & 128)) halt();
    __atomic_fetch_or(&at_gate, 1u << current_cpu_id(), __ATOMIC_RELEASE);
    // A descheduled vCPU must not block unrelated entrants while the
    // gate is free. Poll read-only until a new acquisition is possible.
    do {
        while (__atomic_load_n(&gate, __ATOMIC_RELAXED)) asm volatile("yield");
    } while (__atomic_exchange_n(&gate, 1u, __ATOMIC_ACQUIRE));
    local = true;
}
void kernel_gate_leave() {
    auto& local = held[current_cpu_id()];
    if (!local) halt();
    __atomic_fetch_and(&at_gate, ~(1u << current_cpu_id()), __ATOMIC_RELEASE);
    local = false;
    __atomic_store_n(&gate, 0u, __ATOMIC_RELEASE);
}
bool park_vm_peers(u64 mask) {
    if (!held[current_cpu_id()] || (mask & ~u64{online_cpu_mask()})) return false;
    const u64 start = execution_counter();
    for (u32 cpu = 0; cpu < cpu_capacity; ++cpu)
        if ((mask & (1ull << cpu)) && !(__atomic_load_n(&at_gate, __ATOMIC_ACQUIRE) & (1u << cpu)) &&
            !request_reschedule(cpu)) return false;
    while (mask & ~u64{__atomic_load_n(&at_gate, __ATOMIC_ACQUIRE)}) {
        if (execution_counter() - start >= frequency) return false;
        asm volatile("yield");
    }
    return true;
}
u64 scheduler_idle_stack() { return reinterpret_cast<u64>(kernel_stack_top) - current_cpu_id() * 20480ull; }
void wait_for_interrupt(bool idle) {
    const bool backoff = idle && current_cpu_id() != 0;
    if (backoff) {
        asm volatile("msr cntv_cval_el0, %0\n isb" :: "r"(execution_counter() + 10 * interval) : "memory");
    }
    kernel_gate_leave();
    // A masked pending physical interrupt wakes WFI. Unmask briefly to
    // deliver it before reacquiring the shared gate.
    asm volatile("dsb sy\n wfi\n msr daifclr, #2\n isb\n msr daifset, #2" ::: "memory");
    kernel_gate_enter();
    if (backoff) reload_timer();
}
bool request_reschedule(u32 cpu) {
    if (cpu >= cpu_capacity || !(online_cpu_mask() & (1u << cpu))) return false;
    if (cpu != current_cpu_id()) return platform::signal_cpu(cpu);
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
    if (!frequency) frequency = rate;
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
    if (!interval) interval = frequency * clock::resolution_ns / 1000000000;
    if (!interval || interval * 1000000000 != frequency * clock::resolution_ns) return false;
    auto& next = deadlines[current_cpu_id()];
    next = execution_counter() + interval;
    asm volatile("msr cntv_cval_el0, %0\n msr cntv_ctl_el0, %1\n isb"
                 :: "r"(next), "r"(u64{1}) : "memory");
    return true;
}
void reload_timer() {
    auto& next = deadlines[current_cpu_id()];
    next = (current_cpu_id() ? execution_counter() : next) + interval;
    asm volatile("msr cntv_cval_el0, %0\n isb" :: "r"(next) : "memory");
}
}

namespace xos::arch {
namespace {
bool released;
struct alignas(64) secondary_context { u64 upper, lower, control, translation, cpu; };
secondary_context contexts[cpu_capacity];
extern "C" void arm_secondary_entry();
}
bool start_secondary(u32 cpu, u64 target) {
    if (!cpu || cpu >= cpu_capacity || !paging_register_cpu(cpu)) return false;
    auto& context = contexts[cpu];
    asm volatile("mrs %0, ttbr1_el1\n mrs %1, ttbr0_el1\n mrs %2, sctlr_el1\n mrs %3, tcr_el1"
                 : "=r"(context.upper), "=r"(context.lower), "=r"(context.control), "=r"(context.translation));
    context.cpu = cpu;
    // Clean the handoff for the first physical reads with caches disabled.
    asm volatile("dc cvac, %0\n dc cvac, %1\n dsb sy" :: "r"(&context), "r"(&context.cpu) : "memory");
    register u64 function asm("x0") = 0xc4000003; // PSCI CPU_ON, 64-bit
    register u64 affinity asm("x1") = target;
    register u64 entry asm("x2") = reinterpret_cast<u64>(&arm_secondary_entry) & 0xffffffffffffull;
    register u64 argument asm("x3") = translation::pa(&context);
    asm volatile("hvc #0" : "+r"(function), "+r"(affinity), "+r"(entry), "+r"(argument)
                 :: "x4","x5","x6","x7","x8","x9","x10","x11","x12","x13","x14","x15","x16","x17","cc","memory");
    if (function) return false;
    const u64 start = execution_counter();
    while (!(online_cpu_mask() & (1u << cpu))) {
        if (execution_counter() - start > frequency * 2) return false;
        asm volatile("yield");
    }
    return true;
}
extern "C" [[noreturn]] void arm_secondary_main() {
    const u32 cpu = current_cpu_id();
    if (!cpu || cpu >= cpu_capacity || !platform::secondary_interrupts_init(cpu)) halt();
    publish_cpu(cpu);
    while (!__atomic_load_n(&released, __ATOMIC_ACQUIRE)) asm volatile("wfe");
    tasks_enter_cpu();
}
void release_application_processors() {
    kernel_gate_enter();
    __atomic_store_n(&released, true, __ATOMIC_RELEASE);
    asm volatile("dsb ish\n sev" ::: "memory");
}
}
