// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include <xos/clock.hpp>

namespace xos::clock {
namespace {
// BSP IRQ0 is the sole writer. AP local timers only schedule; readers may run
// on any CPU, and never infer elapsed time from how many IPIs were delivered.
u64 tick_count;
}
u64 ticks() { return __atomic_load_n(&tick_count, __ATOMIC_ACQUIRE); }
u64 monotonic_ns() {
    const u64 value = ticks();
    return value > (~u64{0} - 1) / resolution_ns
        ? ~u64{0} - 1 : value * resolution_ns;
}
void timer_interrupt() {
    const u64 value = __atomic_load_n(&tick_count, __ATOMIC_RELAXED);
    if (value != ~u64{0}) { __atomic_store_n(&tick_count, value + 1, __ATOMIC_RELEASE); }
}
}
