// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include <xos/platform.hpp>
#include "../../core/realtime.hpp"
#include "../../arch/aarch64/bootstrap.hpp"
#include "layout.hpp"

namespace xos::platform {
namespace {
constinit clock::realtime_origin utc;
u64 boot_seconds = apple_vz::no_time;
}
u64 debug_uart_address() { return 0; }
early_writer begin_early_console() { return nullptr; } // Logs start in RAM.

void set_boot_utc(u64 seconds) { boot_seconds = seconds; }
bool realtime_clock_init(u64 monotonic_ns) { return utc.set(boot_seconds, monotonic_ns); }
i64 realtime_clock_ns(u64 monotonic_ns) { return utc.read(monotonic_ns); }
}
