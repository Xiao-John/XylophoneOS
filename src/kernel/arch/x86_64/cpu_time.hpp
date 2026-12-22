// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#pragma once
#include <xos/types.hpp>

namespace xos::arch {
u64 execution_counter();
bool execution_clock_init();
bool execution_clock_ready();
u64 execution_time_ns(u64 cycles);
u64 execution_resolution_ns();
}
