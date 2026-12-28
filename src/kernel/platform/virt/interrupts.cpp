// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include <xos/clock.hpp>
#include <xos/format.hpp>
#include "../../arch/aarch64/cpu.hpp"
#include "../../arch/aarch64/bootstrap.hpp"
#include "../../arch/aarch64/translation.hpp"

namespace xos::platform {
namespace {
constexpr u64 distributor = 0x08000000, interface = 0x08010000;
volatile u32& reg(u64 address) {
    return *reinterpret_cast<volatile u32*>(arch::translation::direct + address);
}
void barrier() { arch::device_barrier(); arch::instruction_barrier(); }
}
void interrupts_init() {
    if (!arch::map_boot_device(distributor) || !arch::map_boot_device(interface)) {
        format::text("[boot] result=failed reason=gic_map\r\n");
        arch::halt();
    }
    // GICv2, one non-secure CPU. Disable all firmware IRQs, then enable
    // the single banked virtual timer PPI at priority 0x80.
    reg(interface) = 0;
    reg(distributor) = 0;
    barrier();
    const u32 words = 1 + (reg(distributor + 4) & 31);
    for (u32 i = 0; i < words; ++i) {
        reg(distributor + 0x180 + 4 * i) = ~u32{0};
        reg(distributor + 0x280 + 4 * i) = ~u32{0};
    }
    constexpr u32 irq = arch::local_timer_vector;
    reg(distributor + 0x400 + (irq & ~3u)) = 0x80808080;
    reg(distributor + 0x100) = 1u << irq;
    reg(interface + 4) = 0xff;
    reg(interface + 8) = 0;
    reg(distributor) = 1;
    reg(interface) = 1;
    barrier();
    if (!arch::start_timer()) {
        format::text("[boot] result=failed reason=timer\r\n");
        arch::halt();
    }
    format::text("[virt] gic=v2 timer=cntv ppi=27 tick_ns=");
    format::decimal(clock::resolution_ns);
    format::text("\r\n");
}
u32 acknowledge_interrupt() { return reg(interface + 12); }
void complete_interrupt(u32 token) {
    barrier();
    reg(interface + 16) = token;
    barrier();
}
void irq_mask(u8 irq) {
    reg(distributor + 0x180 + (irq / 32) * 4) = 1u << (irq % 32);
    barrier();
}
void timer_interrupt() { clock::timer_interrupt(); }
} // namespace xos::platform

namespace xos::platform {
bool signal_cpu(u32) { return false; }
bool secondary_interrupts_init(u32) { return false; }
}
