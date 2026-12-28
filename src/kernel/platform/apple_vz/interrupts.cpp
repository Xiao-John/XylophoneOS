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
using apple_vz::redistributor;
constexpr u64 private_frame = redistributor + 0x10000;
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
    if (!arch::map_boot_device(distributor) || !arch::map_boot_device(redistributor) ||
        !arch::map_boot_device(private_frame)) return false;
    // No SPIs are routed in this polling profile. Disable firmware interrupts
    // before enabling non-secure affinity routing and the sole private timer.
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
    reg(redistributor + 0x14) = reg(redistributor + 0x14) & ~2u;
    if (!drained(redistributor + 0x14, 4)) return false;
    reg(private_frame + 0x180) = ~u32{0};
    if (!drained(redistributor, 1u << 3)) return false;
    reg(private_frame + 0x280) = ~u32{0};
    reg(private_frame + 0x380) = ~u32{0};
    constexpr u32 irq = arch::local_timer_vector;
    reg(private_frame + 0x80) = ~u32{0};
    reg(private_frame + 0x400 + (irq & ~3u)) = 0x80808080;
    reg(private_frame + 0x100) = 1u << irq;
    reg(distributor) = (1u << 4) | 3;
    if (!drained(distributor, 1u << 31) || !arch::gic_v3::enable()) return false;
    return arch::start_timer();
}
}
void interrupts_init() {
    if (!setup()) {
        format::text("[boot] result=failed reason=gic_v3_timer\r\n");
        arch::halt();
    }
    format::text("[apple_vz] gic=v3 timer=cntv ppi=27 tick_ns=");
    format::decimal(clock::resolution_ns);
    format::text("\r\n");
}
u32 acknowledge_interrupt() { return arch::gic_v3::acknowledge(); }
void complete_interrupt(u32 token) { arch::gic_v3::complete(token); }
void irq_mask(u8 irq) {
    reg((irq < 32 ? private_frame : distributor) + 0x180 + 4u * (irq / 32u)) = 1u << (irq % 32);
    arch::device_barrier();
}
void timer_interrupt() { clock::timer_interrupt(); }
}
