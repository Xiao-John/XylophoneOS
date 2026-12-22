// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include "smp.hpp"
#include "cpu_time.hpp"
#include "interrupt_entry.hpp"
#include "../../core/io_permission_mailbox.hpp"
#include "../../core/tlb_mailbox.hpp"
#include <xos/format.hpp>
#include <xos/memory.hpp>
#include <xos/platform.hpp>

namespace xos::arch {
namespace {
constexpr u64 lapic_virtual = 0x30fff000;
constexpr u32 no_owner = ~u32{0};
struct cpu_record {
    u32 hardware_id = 0;
    u32 startup = 0; // 1 admitted to startup, 2 initializing, 3 ready, 4 rejected
    bool gate_held = false;
    alignas(16) u8 stack[16384]{};
} cpus[cpu_capacity];
u32 configured_cpus = 1;
u32 active_cpus = 1;
u32 gate_owner = no_owner;
u64 lapic_physical;
bool lapic_ready, runtime_ready, released;
constinit tlb::mailboxes<cpu_capacity> shootdowns;
// The gate serializes initiators. Keep the first failure for diagnostics
// without printing while the page-table entry is temporarily detached.
struct tlb_failure {
    u64 targets, missing, identity, generation, elapsed_ns, limit_ns;
    u32 initiator;
    bool pending;
} first_tlb_failure{};
void report_tlb_failure() {
    auto& failure = first_tlb_failure;
    failure.pending = false;
    format::text("[smp] event=tlb_wait_failed cpu="); format::decimal(failure.initiator);
    format::text(" targets="); format::decimal(failure.targets);
    format::text(" missing="); format::decimal(failure.missing);
    format::text(" identity="); format::decimal(failure.identity);
    format::text(" generation="); format::decimal(failure.generation);
    format::text(" elapsed_ns="); format::decimal(failure.elapsed_ns);
    format::text(" limit_ns="); format::decimal(failure.limit_ns);
    format::text("\r\n");
}
constinit io_permissions::mailboxes<cpu_capacity> io_revocations;
u64 next_io_revocation_generation = 2;
extern "C" const u8 ap_trampoline_begin[], ap_trampoline_end[];
extern "C" [[noreturn]] void application_processor_entry(u32 index);

u32 hardware_id() {
    u32 a = 1, b, c = 0, d;
    __asm__ volatile("cpuid" : "+a"(a), "=b"(b), "+c"(c), "=d"(d));
    return b >> 24;
}
u32 apic_read(u32 offset) {
    return *reinterpret_cast<volatile u32*>(lapic_virtual + offset);
}
void apic_write(u32 offset, u32 value) {
    *reinterpret_cast<volatile u32*>(lapic_virtual + offset) = value;
    (void)apic_read(0x20); // drain the uncached posted write
}
void pause() { __asm__ volatile("pause" ::: "memory"); }
bool elapsed(u64 start, u64 nanoseconds) {
    return execution_time_ns(execution_counter() - start) >= nanoseconds;
}
void delay(u64 nanoseconds) {
    const u64 start = execution_counter();
    while (!elapsed(start, nanoseconds)) pause();
}
bool icr_idle() {
    const u64 start = execution_counter();
    while (apic_read(0x300) & (1u << 12)) {
        if (elapsed(start, 10000000)) return false;
        pause();
    }
    return true;
}
bool send_ipi(u32 cpu, u32 command) {
    if (!lapic_ready || cpu >= configured_cpus || !icr_idle()) return false;
    apic_write(0x310, cpus[cpu].hardware_id << 24);
    apic_write(0x300, command);
    return icr_idle();
}
bool enable_local_apic(bool bootstrap) {
    u32 low, high;
    __asm__ volatile("rdmsr" : "=a"(low), "=d"(high) : "c"(0x1bu));
    if (high || (low & (1u << 10)) || (u64{low} & 0xfffff000) != lapic_physical) return false;
    low |= 1u << 11;
    __asm__ volatile("wrmsr" :: "a"(low), "d"(high), "c"(0x1bu) : "memory");
    apic_write(0x80, 0);
    apic_write(0x320, 1u << 16);
    apic_write(0x330, 1u << 16);
    apic_write(0x340, 1u << 16);
    apic_write(0x350, bootstrap ? (7u << 8) : (1u << 16)); // BSP virtual wire
    apic_write(0x360, 1u << 16);
    apic_write(0x370, 1u << 16);
    apic_write(0xf0, (1u << 8) | spurious_vector);
    apic_write(0xb0, 0);
    if (!bootstrap) {
        // Calibrate this CPU's own quantum timer. Only BSP IRQ0 advances the
        // system monotonic clock; AP timer delivery never changes that clock.
        apic_write(0x3e0, 3); // divide by 16
        apic_write(0x380, ~u32{0});
        delay(10000000);
        const u32 quantum = ~u32{0} - apic_read(0x390);
        apic_write(0x380, 0);
        if (!quantum || quantum == ~u32{0}) return false;
        apic_write(0x320, (1u << 17) | local_timer_vector);
        apic_write(0x380, quantum);
    }
    return (apic_read(0x20) >> 24) == hardware_id();
}
[[noreturn]] void reject_ap() {
    // This CPU has never entered a user address space or the allocator.
    for (;;) __asm__ volatile("cli; hlt" ::: "memory");
}
}

void cpu_topology_init(const boot_info& info) {
    const u32 bootstrap = hardware_id();
    cpus[0].hardware_id = bootstrap;
    const auto* topology = boot_cpus(info);
    if (!topology || topology->status != 1 || topology->count < 2) return;
    bool found = false;
    for (u32 i = 0; i < topology->count; ++i) if (topology->hardware_ids[i] == bootstrap) found = true;
    if (!found) {
        format::text("[smp] state=single reason=bootstrap_not_in_topology\r\n");
        return;
    }
    lapic_physical = topology->interrupt_controller_address;
    for (u32 i = 0; i < topology->count; ++i) {
        if (topology->hardware_ids[i] != bootstrap)
            cpus[configured_cpus++].hardware_id = topology->hardware_ids[i];
    }
}
u32 current_cpu_id() {
    if (configured_cpus == 1) return 0;
    const u32 id = hardware_id();
    for (u32 i = 0; i < configured_cpus; ++i) if (cpus[i].hardware_id == id) return i;
    reject_ap();
}
u32 online_cpu_mask() { return __atomic_load_n(&active_cpus, __ATOMIC_ACQUIRE); }
u32 online_cpu_count() {
    const u32 mask = online_cpu_mask();
    return (mask & 1) + ((mask >> 1) & 1) + ((mask >> 2) & 1) + ((mask >> 3) & 1);
}

bool start_application_processors() {
    if (configured_cpus == 1) return true;
    if (!execution_clock_ready() || map_device_page(lapic_virtual, lapic_physical) != memory_result::none ||
        !prepare_ap_trampoline(ap_trampoline_begin, static_cast<u64>(ap_trampoline_end - ap_trampoline_begin))) {
        format::text("[smp] state=single reason=startup_prerequisite\r\n");
        return false;
    }
    u32 a = 1, b, c = 0, d;
    __asm__ volatile("cpuid" : "+a"(a), "=b"(b), "+c"(c), "=d"(d));
    if (!(d & (1u << 9)) || !enable_local_apic(true)) return false;
    lapic_ready = true;
    struct startup_record { u32 hardware, index; u64 stack, entry, root; };
    static_assert(sizeof(startup_record) == 32);
    auto* count = reinterpret_cast<u32*>(0x6c00);
    auto* records = reinterpret_cast<startup_record*>(0x6c08);
    *count = configured_cpus;
    for (u32 i = 0; i < configured_cpus; ++i) {
        records[i] = {cpus[i].hardware_id, i, reinterpret_cast<u64>(cpus[i].stack + sizeof(cpus[i].stack)),
            reinterpret_cast<u64>(application_processor_entry), kernel_address_space()};
        if (i) __atomic_store_n(&cpus[i].startup, 1, __ATOMIC_RELEASE);
    }
    bool complete = true;
    for (u32 i = 1; i < configured_cpus; ++i) {
        bool delivered = send_ipi(i, 0xc500); // INIT assert, level triggered
        delay(10000000);
        delivered = send_ipi(i, 0x8500) && delivered; // deassert
        delay(200000);
        delivered = send_ipi(i, 0x4607) && delivered;
        delay(200000);
        if (__atomic_load_n(&cpus[i].startup, __ATOMIC_ACQUIRE) != 3)
            delivered = send_ipi(i, 0x4607) && delivered;
        const u64 start = execution_counter();
        while (delivered && __atomic_load_n(&cpus[i].startup, __ATOMIC_ACQUIRE) < 3 &&
               !elapsed(start, 100000000)) pause();
        u32 state = __atomic_load_n(&cpus[i].startup, __ATOMIC_ACQUIRE);
        if (state == 3 && paging_register_cpu(i)) {
            __atomic_fetch_or(&active_cpus, 1u << i, __ATOMIC_RELEASE);
        } else {
            // A late AP must fail its release CAS and park. Timeout is not an
            // offlining proof for any CPU that has entered runtime.
            __atomic_exchange_n(&cpus[i].startup, 4, __ATOMIC_ACQ_REL);
            complete = false;
        }
        format::text("[smp] cpu="); format::decimal(i);
        format::text(" hardware_id="); format::decimal(cpus[i].hardware_id);
        format::text((online_cpu_mask() & (1u << i)) ? " state=ready\r\n" : " state=start_failed\r\n");
    }
    return complete;
}

extern "C" [[noreturn]] void application_processor_entry(u32 index) {
    if (!index || index >= configured_cpus || current_cpu_id() != index) reject_ap();
    u32 expected = 1;
    if (!__atomic_compare_exchange_n(&cpus[index].startup, &expected, 2, false,
                                     __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) reject_ap();
    exceptions_init_cpu(reinterpret_cast<u64>(cpus[index].stack + sizeof(cpus[index].stack)));
    if (!enable_local_apic(false)) {
        __atomic_store_n(&cpus[index].startup, 4, __ATOMIC_RELEASE);
        reject_ap();
    }
    expected = 2;
    if (!__atomic_compare_exchange_n(&cpus[index].startup, &expected, 3, false,
                                     __ATOMIC_RELEASE, __ATOMIC_RELAXED)) reject_ap();
    while (!__atomic_load_n(&released, __ATOMIC_ACQUIRE)) pause();
    if (__atomic_load_n(&cpus[index].startup, __ATOMIC_ACQUIRE) != 3 ||
        !(online_cpu_mask() & (1u << index))) reject_ap();
    tasks_enter_cpu();
}
void release_application_processors() {
    __atomic_store_n(&runtime_ready, online_cpu_count() > 1, __ATOMIC_RELEASE);
    kernel_gate_enter();
    __atomic_store_n(&released, true, __ATOMIC_RELEASE);
}
void local_apic_acknowledge() { if (lapic_ready) apic_write(0xb0, 0); }
bool request_reschedule(u32 cpu) {
    return cpu < cpu_capacity && (online_cpu_mask() & (1u << cpu)) &&
        (cpu == current_cpu_id() || send_ipi(cpu, reschedule_vector));
}
void reschedule_other_cpus() {
    const u32 local = current_cpu_id(), mask = online_cpu_mask();
    for (u32 i = 0; i < configured_cpus; ++i)
        if (i != local && (mask & (1u << i))) (void)request_reschedule(i);
}
void kernel_gate_enter() {
    if (!__atomic_load_n(&runtime_ready, __ATOMIC_ACQUIRE)) return;
    const u32 cpu = current_cpu_id();
    if (cpus[cpu].gate_held) halt();
    for (;;) {
        u32 expected = no_owner;
        if (__atomic_compare_exchange_n(&gate_owner, &expected, cpu, false,
                                         __ATOMIC_ACQUIRE, __ATOMIC_RELAXED)) break;
        poll_remote_enforcement();
        pause();
    }
    cpus[cpu].gate_held = true;
    poll_remote_enforcement();
}
void kernel_gate_leave() {
    if (!__atomic_load_n(&runtime_ready, __ATOMIC_ACQUIRE)) return;
    auto& cpu = cpus[current_cpu_id()];
    if (!cpu.gate_held) halt();
    if (first_tlb_failure.pending) report_tlb_failure();
    cpu.gate_held = false;
    __atomic_store_n(&gate_owner, no_owner, __ATOMIC_RELEASE);
}
bool kernel_gate_held() { return cpus[current_cpu_id()].gate_held; }
u64 scheduler_idle_stack() {
    auto& cpu = cpus[current_cpu_id()];
    return reinterpret_cast<u64>(cpu.stack + sizeof(cpu.stack));
}
void poll_tlb_shootdown() {
    (void)shootdowns.consume(current_cpu_id(), [](tlb::ticket) {
        // No PCID/global user mappings. Reloading CR3 invalidates the entire
        // current context even when a stale request names an earlier root.
        __asm__ volatile("mov %%cr3, %%rax; mov %%rax, %%cr3" ::: "rax", "memory");
        return true;
    });
}
void poll_io_permission_revocation() {
    (void)io_revocations.consume(current_cpu_id(), [](io_permissions::snapshot permissions) {
        if (!set_user_io_permissions(permissions.first, permissions.length,
                                     permissions.pc_speaker)) halt();
        return true;
    });
}
void poll_remote_enforcement() {
    poll_tlb_shootdown();
    poll_io_permission_revocation();
}
void synchronize_user_io_permissions(u32 targets, u32 first, u32 length, bool pc_speaker) {
    if (!targets) return;
    const u32 mask = online_cpu_mask();
    if ((targets & ~mask) || (online_cpu_count() > 1 && !kernel_gate_held()) ||
        next_io_revocation_generation > ~u64{0} - 2) halt();
    const u32 local = current_cpu_id();
    const u64 generation = next_io_revocation_generation;
    next_io_revocation_generation += 2;
    const io_permissions::snapshot permissions{first, length, pc_speaker};
    for (u32 cpu = 0; cpu < cpu_capacity; ++cpu) {
        if (cpu != local && (targets & (1u << cpu)) &&
            !io_revocations.publish(cpu, generation, permissions)) halt();
    }
    if ((targets & (1u << local)) && !set_user_io_permissions(first, length, pc_speaker)) halt();
    for (u32 cpu = 0; cpu < cpu_capacity; ++cpu) {
        if (cpu == local || !(targets & (1u << cpu))) continue;
        while (!send_ipi(cpu, shootdown_vector)) pause();
    }
    for (;;) {
        bool complete = true;
        for (u32 cpu = 0; cpu < cpu_capacity; ++cpu) {
            if (cpu != local && (targets & (1u << cpu)) &&
                !io_revocations.complete(cpu, generation)) complete = false;
        }
        if (complete) return;
        // A target blocked on the kernel gate consumes this mailbox while
        // spinning, so acknowledgement does not depend on taking that gate.
        poll_remote_enforcement();
        pause();
    }
}
bool synchronize_tlb(tlb::ticket request, u64 targets, u64 timeout_ns) {
    if (!targets) return true;
    const u32 mask = online_cpu_mask();
    if (targets & ~u64{mask}) return false;
    const u32 local = current_cpu_id();
    if (targets == (u64{1} << local)) {
        // A locally owned batch reserved its generation before side effects.
        // Local invalidation needs neither mailbox capacity nor a remote ACK.
        __asm__ volatile("mov %%cr3, %%rax; mov %%rax, %%cr3" ::: "rax", "memory");
        return true;
    }
    u64 sequences[cpu_capacity]{};
    for (u32 i = 0; i < cpu_capacity; ++i) {
        if (!(targets & (u64{1} << i))) continue;
        sequences[i] = shootdowns.publish(i, request);
        if (!sequences[i]) return false;
    }
    for (u32 i = 0; i < cpu_capacity; ++i) {
        if (!sequences[i]) continue;
        if (i == local) poll_remote_enforcement();
        else if (!send_ipi(i, shootdown_vector)) return false;
    }
    const u64 start = execution_counter();
    u64 missing = 0, sampled_ns = 0;
    if (shootdowns.wait(sequences, [&]() {
            if (!execution_clock_ready()) return true;
            sampled_ns = execution_time_ns(execution_counter() - start);
            return sampled_ns >= timeout_ns;
        }, pause, &missing)) return true;
    if (!first_tlb_failure.targets)
        first_tlb_failure = {targets, missing, request.identity, request.generation,
                             sampled_ns, timeout_ns, local, true};
    return false;
}
}
