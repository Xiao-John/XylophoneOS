// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#pragma once
#include <xos/process_abi.hpp>

namespace xos::clock {
// The platform samples its UTC source once. Every subsequent reading advances
// by the same amount as the system monotonic clock, with checked conversion.
class realtime_origin {
    static constexpr u64 billion = 1000000000;
    static constexpr u64 maximum = (~u64{0}) >> 1;
    u64 base_ns = 0;
    u64 sampled_at = 0;
    bool valid = false;
public:
    constexpr bool set(u64 seconds, u64 monotonic_ns) {
        valid = seconds <= maximum / billion;
        if (valid) {
            base_ns = seconds * billion;
            sampled_at = monotonic_ns;
        }
        return valid;
    }
    constexpr i64 read(u64 monotonic_ns) const {
        if (!valid || monotonic_ns < sampled_at || monotonic_ns - sampled_at > maximum - base_ns)
            return realtime_error_io;
        return static_cast<i64>(base_ns + (monotonic_ns - sampled_at));
    }
};
} // namespace xos::clock
