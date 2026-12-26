// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#pragma once
#include <xos/types.hpp>

namespace xos::clock {
inline constexpr u64 resolution_ns = 10000000;
u64 ticks();
u64 monotonic_ns();
// Internal tick writer. Called only for the designated platform time source.
void timer_interrupt();
}
