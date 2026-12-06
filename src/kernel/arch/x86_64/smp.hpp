// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <xos/boot_info.hpp>
#include "../../core/tlb_rendezvous.hpp"

namespace xos::arch {
inline constexpr u32 cpu_capacity = boot_cpu_capacity;
inline constexpr u32 reschedule_vector = 240;
inline constexpr u32 shootdown_vector = 241;
inline constexpr u32 local_timer_vector = 242;
inline constexpr u32 spurious_vector = 255;

// The loader supplies identities; CPUID identifies the executing processor.
// A user-writable segment selector/base is never trusted as a CPU identity.
void cpu_topology_init(const boot_info& info);
u32 current_cpu_id();
u32 online_cpu_mask();
u32 online_cpu_count();
bool start_application_processors();
void release_application_processors();
void local_apic_acknowledge();
bool request_reschedule(u32 cpu);
void reschedule_other_cpus();

// The initial runtime serializes shared kernel objects, while independently
// owned processes execute user code concurrently. No IPC or IRQ wait may hold
// this gate. Waiters poll the lock-independent TLB mailbox with IF=0.
void kernel_gate_enter();
void kernel_gate_leave();
bool kernel_gate_held();
u64 scheduler_idle_stack();
void poll_tlb_shootdown();
bool synchronize_tlb(tlb::ticket request, u64 targets, u64 timeout_ns);

bool paging_register_cpu(u32 cpu);
bool prepare_ap_trampoline(const u8* bytes, u64 length);
u64 kernel_address_space();
void exceptions_init_cpu(u64 stack_top);
[[noreturn]] void tasks_enter_cpu();
}
