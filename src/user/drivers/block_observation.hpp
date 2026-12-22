// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#pragma once
#include <xos/abi_types.hpp>

namespace xos::block_observation {
inline constexpr u32 counters_known = 1u << 0, geometry_known = 1u << 1,
    ready = 1u << 2, failed = 1u << 3, read_only = 1u << 4,
    counters_saturated = 1u << 5, result_known = 1u << 6,
    close_result_known = 1u << 7, last_reset_confirmed = 1u << 8;
inline constexpr u32 backend_ata = 1, backend_virtio = 2, backend_nvme = 3;

// Provider-local observations, copied without touching a device. Geometry is
// the last admitted geometry, not a fresh hardware check. Reset confirmation
// describes the last reset attempt; it does not attest kernel DMA reclamation.
struct snapshot {
    u32 backend = 0, flags = 0;
    u64 sectors = 0;
    u32 logical_block_bytes = 0, queue_capacity = 0, in_flight = 0;
    u32 available_index = 0, used_index = 0;
    u64 submitted = 0, completed = 0, failures = 0;
    u64 flush_submitted = 0, flush_completed = 0;
    u64 reset_attempts = 0, reset_completed = 0;
    i64 last_result = 0, last_close_result = 0;

    void increment(u64& counter) {
        if (counter == ~u64{0}) flags |= counters_saturated;
        else ++counter;
    }
};
}
