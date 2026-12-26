// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include <xos/platform.hpp>
#include "../../core/realtime.hpp"
#include "../../arch/aarch64/bootstrap.hpp"
#include "../../arch/aarch64/translation.hpp"

namespace xos::platform {
namespace {
constexpr u64 pl031 = 0x09010000;
constinit clock::realtime_origin utc;
u32 read_register(u64 offset) {
    return *reinterpret_cast<const volatile u32*>(arch::translation::direct + pl031 + offset);
}
}

bool realtime_clock_init(u64 monotonic_ns) {
    utc = {};
    // Read the PrimeCell part number and one UTC seconds sample. There is no
    // RTC alarm, interrupt or time-setting path in the kernel.
    if (!arch::map_boot_device(pl031) || read_register(0xfe0) != 0x31 ||
        (read_register(0xfe4) & 15) != 0) return false;
    return utc.set(read_register(0), monotonic_ns);
}

i64 realtime_clock_ns(u64 monotonic_ns) { return utc.read(monotonic_ns); }
} // namespace xos::platform
