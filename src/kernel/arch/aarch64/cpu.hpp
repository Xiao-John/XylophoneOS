// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#pragma once
#include <xos/boot_info.hpp>
#include "frame.hpp"

namespace xos::arch {
inline constexpr u32 cpu_capacity = boot_cpu_capacity;
inline constexpr u32 local_timer_vector = 27;
inline u32 current_cpu_id() { return 0; }
inline u32 online_cpu_mask() { return 1; }
inline u32 online_cpu_count() { return 1; }
bool request_reschedule(u32 cpu);
inline void device_barrier() { asm volatile("dsb sy" ::: "memory"); }
inline void instruction_barrier() { asm volatile("isb" ::: "memory"); }
void kernel_gate_enter();
void kernel_gate_leave();
void wait_for_interrupt();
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
u32 acknowledge_interrupt();
void complete_interrupt(u32 token);
}
