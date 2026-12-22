// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#pragma once
#include <stdint.h>

namespace xypm_ghcr_deadline {
// Metadata retains the existing 10-minute total.  A verified, bounded layer
// gets a fresh deadline proportional to its size at 8 KiB/s plus 10 minutes.
// The input bound is supplied by the XPK parser; zero and overflow fail closed.
inline bool layer(int64_t now, uint64_t bytes, uint64_t maximum, uint64_t& deadline) {
    if (now < 0 || !bytes || bytes > maximum) return false;
    constexpr uint64_t rate = 8192, second_ns = 1000000000;
    const uint64_t seconds = 600 + bytes / rate + (bytes % rate != 0);
    const uint64_t remaining = uint64_t(INT64_MAX - now);
    if (seconds > remaining / second_ns) return false;
    deadline = uint64_t(now) + seconds * second_ns;
    return true;
}
}
