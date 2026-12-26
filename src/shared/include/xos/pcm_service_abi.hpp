// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#pragma once
#include <xos/abi_types.hpp>

namespace xos::pcm {
inline constexpr char service_name[] = "xos-pcm";
inline constexpr u32 version = 1, header_bytes = 64, payload_bytes = 3840;
inline constexpr u32 sample_rate = 48000, channels = 2, frame_bytes = 4, format_s16le = 1;
inline constexpr u32 max_sessions = 4, session_slots = max_sessions + 1, queue_frames = 2048;
// Leave one application slot outside any one inherited process-budget domain.
inline constexpr u32 sessions_per_domain = max_sessions - 1;
inline constexpr u64 max_request_ns = 30000000000ull, reply_timeout_ns = 500000000ull;
inline constexpr u64 handshake_timeout_ns = 500000000ull, idle_ns = 60000000000ull;
inline constexpr i64 invalid = -301, denied = -302, resources = -303, would_block = -304;
inline constexpr i64 timeout = -305, closed = -306, io = -307, unsupported = -308;
enum class operation : u32 { information = 1, write = 2, status = 3, drain = 4, cancel = 5, close = 6, stop = 7 };
struct bootstrap { u32 revision, size; u64 grant; };
struct message {
    u32 revision;
    operation action;
    u64 sequence, deadline, object;
    i64 result;
    u32 frames, rate;
    u16 channel_count, format;
    u32 flags;
    u64 reserved;
    u8 data[payload_bytes];
};
struct snapshot {
    u32 rate, channel_count, format, capacity_frames, sessions, session_capacity;
    u64 accepted, submitted, consumed, cancelled, underruns, generation;
};
static_assert(sizeof(bootstrap) == 16 && sizeof(message) == header_bytes + payload_bytes);
static_assert(__builtin_offsetof(message, data) == header_bytes && sizeof(snapshot) == 72);
}
