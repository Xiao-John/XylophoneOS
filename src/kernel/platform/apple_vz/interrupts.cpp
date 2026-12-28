// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include <xos/clock.hpp>
#include <xos/format.hpp>
#include "../../arch/aarch64/bootstrap.hpp"
#include "../../arch/aarch64/gic_v3.hpp"
#include "../../arch/aarch64/translation.hpp"
#include "layout.hpp"

namespace xos::platform {
namespace {
using apple_vz::distributor;
static_assert(arch::cpu_capacity == apple_vz::topology_capacity);
apple_vz::cpu_topology topology;
u64 frames[arch::cpu_capacity];
volatile u32& reg(u64 address) {
    return *reinterpret_cast<volatile u32*>(arch::translation::direct + address);
}
bool drained(u64 address, u32 mask) {
    arch::device_barrier();
    for (u32 attempt = 0; attempt < 100000; ++attempt)
        if (!(reg(address) & mask)) return true;
    return false;
}
bool setup() {
    if (!topology.count || topology.count > arch::cpu_capacity || topology.reserved ||
        topology.affinity[0] || !arch::map_boot_device(distributor)) return false;
    for (u32 i = 0; i < topology.count; ++i) {
        const u64 base = apple_vz::redistributor + i * 0x20000;
        if (!arch::map_boot_device(base) || !arch::map_boot_device(base + 0x10000)) return false;
        // VZ exposes GICR_TYPER as a single 64-bit register.
        const u64 typer = *reinterpret_cast<volatile u64*>(arch::translation::direct + base + 8);
        if (bool(typer & 16) != (i + 1 == topology.count)) return false;
        const u32 id = static_cast<u32>(typer >> 32);
        const u64 affinity = (id & 0xffffffu) | (u64{id >> 24} << 32);
        u32 index = 0;
        while (index < topology.count && topology.affinity[index] != affinity) ++index;
        if (index == topology.count || frames[index] || (id & 255) >= 16) return false;
        frames[index] = base;
    }
    // No SPIs are routed in this polling profile. Disable firmware interrupts
    // before enabling non-secure affinity routing and private timers.
    reg(distributor) = 0;
    if (!drained(distributor, 1u << 31)) return false;
    const u32 words = 1 + (reg(distributor + 4) & 31);
    for (u32 i = 1; i < words; ++i) {
        reg(distributor + 0x180 + 4 * i) = ~u32{0};
        reg(distributor + 0x280 + 4 * i) = ~u32{0};
    }
    if (!drained(distributor, 1u << 31)) return false;
    reg(distributor) = 1u << 4; // ARE_NS, non-secure view
    if (!drained(distributor, 1u << 31)) return false;
    reg(distributor) = (1u << 4) | 3;
    return drained(distributor, 1u << 31);
}
}
void set_cpu_topology(const apple_vz::cpu_topology& cpus) { topology = cpus; }
bool secondary_interrupts_init(u32 cpu) {
    u64 id;
    asm volatile("mrs %0, mpidr_el1" : "=r"(id));
    if ((id & 0xff00ffffffull) != topology.affinity[cpu]) return false;
    const u64 redistributor = frames[cpu];
    const u64 private_frame = redistributor + 0x10000;
    reg(redistributor + 0x14) = reg(redistributor + 0x14) & ~2u;
    if (!drained(redistributor + 0x14, 4)) return false;
    reg(private_frame + 0x180) = ~u32{0};
    if (!drained(redistributor, 1u << 3)) return false;
    reg(private_frame + 0x280) = ~u32{0};
    reg(private_frame + 0x380) = ~u32{0};
    constexpr u32 irq = arch::local_timer_vector;
    reg(private_frame + 0x80) = ~u32{0};
    reg(private_frame + 0x400 + (irq & ~3u)) = 0x80808080;
    reg(private_frame + 0x400) = 0x80808080;
    reg(private_frame + 0x100) = (1u << irq) | (1u << arch::reschedule_vector);
    return arch::gic_v3::enable() && arch::start_timer();
}
bool signal_cpu(u32 cpu) {
    const u64 id = topology.affinity[cpu];
    const u64 target = ((id & 0xff00000000ull) << 16) | ((id & 0xff0000) << 16) |
        ((id & 0xff00) << 8) | (u64{arch::reschedule_vector} << 24) | (1ull << (id & 15));
    asm volatile("dsb ishst\n msr icc_sgi1r_el1, %0\n isb" :: "r"(target) : "memory");
    return true;
}
void interrupts_init() {
    if (!setup() || !secondary_interrupts_init(0)) {
        format::text("[boot] result=failed reason=gic_v3_timer\r\n");
        arch::halt();
    }
    for (u32 cpu = 1; cpu < topology.count; ++cpu)
        if (!arch::start_secondary(cpu, topology.affinity[cpu])) arch::halt();
    format::text("[apple_vz] gic=v3 timer=cntv ppi=27 tick_ns=");
    format::decimal(clock::resolution_ns);
    format::text("\r\n");
}
u32 acknowledge_interrupt() { return arch::gic_v3::acknowledge(); }
void complete_interrupt(u32 token) { arch::gic_v3::complete(token); }
void irq_mask(u8 irq) {
    reg((irq < 32 ? frames[arch::current_cpu_id()] + 0x10000 : distributor) + 0x180 + 4u * (irq / 32u)) = 1u << (irq % 32);
    arch::device_barrier();
}
void timer_interrupt() { if (!arch::current_cpu_id()) clock::timer_interrupt(); }
}
