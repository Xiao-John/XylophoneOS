// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#pragma once
#include <xos/boot_info.hpp>
#include "frame.hpp"

namespace xos::arch {
inline constexpr u32 cpu_capacity = 16;
bool park_vm_peers(u64 mask);
bool defer_user_dispatch();
inline constexpr u32 local_timer_vector = 27;
inline u32 current_cpu_id() {
    u64 id;
    asm volatile("mrs %0, tpidr_el1" : "=r"(id));
    return static_cast<u32>(id);
}
u32 online_cpu_mask();
inline u32 online_cpu_count() { return static_cast<u32>(__builtin_popcount(online_cpu_mask())); }
bool paging_register_cpu(u32 cpu);
bool start_secondary(u32 cpu, u64 target);
void publish_cpu(u32 cpu);
void release_application_processors();
[[noreturn]] void tasks_enter_cpu();
inline constexpr u32 reschedule_vector = 1;
bool request_reschedule(u32 cpu);
inline void device_barrier() { asm volatile("dsb sy" ::: "memory"); }
inline void instruction_barrier() { asm volatile("isb" ::: "memory"); }
void kernel_gate_enter();
void kernel_gate_leave();
void wait_for_interrupt(bool idle = false);
u64 scheduler_idle_stack();
u64 execution_counter();
bool execution_clock_init();
bool execution_clock_ready();
u64 execution_time_ns(u64 cycles);
u64 execution_resolution_ns();
bool start_timer();
void reload_timer();
void cpu_interrupt_enter(interrupt_frame*);
void cpu_interrupt_leave(interrupt_frame*);
bool cpu_dispatch_allowed();
void* validate_user_return(interrupt_frame*);
void* reschedule_entry(interrupt_frame*);
void* timer_entry(interrupt_frame*);
void* syscall_entry(interrupt_frame*);
void* user_fault(interrupt_frame*);
}
namespace xos::platform {
bool secondary_interrupts_init(u32 cpu);
bool signal_cpu(u32 cpu);
u32 acknowledge_interrupt();
void complete_interrupt(u32 token);
}
