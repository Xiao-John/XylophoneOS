// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#pragma once

#include <xos/channel_io.hpp>
#include <xos/file_page_cache.hpp>
#include <xos/ipc_v1.hpp>
#include <xos/thread_abi.hpp>
#include <xos/vm.hpp>

namespace xos::file_page_cache::detail {
inline constexpr u32 protocol_version = 1;
inline constexpr u64 fault_timeout_ns = 30000000000ULL;
inline constexpr u64 stats_label = 1, pager_badge = 1, stats_badge = 2;
inline constexpr u32 call_right = static_cast<u32>(ipc_v1_right::call);
inline constexpr u32 stats_index = max_ranges;
enum class step : u32 { start = 1, offer, accept, transferred, commit, committed };

struct imported_range {
    u64 file_offset, bytes;
    u32 source_handle, reserved;
};

struct message {
    u32 version = protocol_version;
    step action{};
    u32 index = 0, count = 0;
    i64 error = 0;
    u64 deadline = 0, endpoint = 0;
    imported_range ranges[max_ranges]{};
};
struct stats_reply {
    u32 version;
    u32 resident_pages;
    u64 hits, misses, fills, evictions;
};
static_assert(sizeof(message) == 136 && sizeof(stats_reply) == 40);
static_assert(max_ranges + 1 <= ipc_v1_max_wait_set_sources);

inline i64 now() { return sdk::syscall(sys_clock_monotonic); }

inline i64 check_deadline(u64 deadline) {
    if (!deadline || deadline > 0x7fffffffffffffffULL) return process_error_invalid;
    const i64 current = now();
    if (current < 0) return current;
    return static_cast<u64>(current) < deadline ? 0 : thread_error_timeout;
}

inline u64 rounded(u64 bytes) { return (bytes + vm_page_size - 1) & ~(vm_page_size - 1); }

inline bool valid_region(u64 offset, u64 bytes) {
    return bytes && offset % vm_page_size == 0 && offset < file::fat32_max_file_bytes &&
        bytes <= file::fat32_max_file_bytes - offset;
}

inline i64 send_message(u32 channel, const message& data, u64 deadline) {
    const i64 current = check_deadline(deadline);
    return current ? current : sdk::channel_send_wait(channel, &data, sizeof(data), deadline);
}

inline i64 receive_message(u32 channel, message& data, u64 deadline) {
    const i64 current = check_deadline(deadline);
    if (current) return current;
    const i64 length = sdk::channel_receive_wait(channel, &data, sizeof(data), deadline);
    if (length < 0) return length;
    return length == sizeof(data) && data.version == protocol_version ? 0 : process_error_state;
}

inline void close_channel(u32 handle) {
    if (handle) (void)sdk::channel_close(handle);
}

inline void release_alias(u64 alias) {
    if (alias) (void)ipc_v1::handle_release(alias, ipc_v1_object_kind::endpoint);
}
}
