// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <xos/process_abi.hpp>
#include <xos/resource_capacity.h>

namespace xos {
// E13-T v1. Numbers 0..37 retain their existing process semantics.
inline constexpr u64 sys_thread_prepare = 38, sys_thread_start = 39, sys_thread_abort = 40;
inline constexpr u64 sys_thread_info = 41, sys_thread_begin_exit = 42, sys_thread_exit = 43;
inline constexpr u64 sys_thread_join = 44, sys_thread_detach = 45, sys_clock_monotonic = 46;
inline constexpr u64 sys_sleep_until = 47, sys_wait_word = 48, sys_wake_word = 49;
inline constexpr u64 sys_thread_stats = 50, sys_process_begin_exit = 51, sys_thread_profile = 52;
inline constexpr u32 thread_abi_version = 1, thread_max_per_process = 4, thread_max_total = 32;
// The original v1 constants describe the legacy opt-in. Explicit sys52 mode 1
// chooses a larger per-process budget without expanding an old ELF's arena.
inline constexpr u64 thread_profile_configure = 1;
inline constexpr u32 thread_configurable_max = XOS_CONFIGURABLE_THREAD_CAPACITY;
inline constexpr u64 thread_profile_extended = 2;
inline constexpr u32 thread_extended_max = XOS_EXTENDED_THREAD_CAPACITY;
// Outside the image, anonymous VM, dynamic-loader heap and device windows.
// The new arena is opt-in; no legacy ELF gains or loses address reservations.
inline constexpr u64 thread_extended_arena_begin = 0x220000000000ull;
inline constexpr u64 thread_arena_begin = 0x70000000, thread_slot_bytes = 0x400000;
inline constexpr u64 thread_extended_arena_end = thread_extended_arena_begin + u64{thread_extended_max} * thread_slot_bytes;
static_assert(thread_extended_arena_end < (u64{1} << 47));
inline constexpr u64 thread_arena_end = thread_arena_begin + thread_max_per_process * thread_slot_bytes;
inline constexpr u64 thread_stack_default = 256 * 1024, thread_stack_min = 64 * 1024;
inline constexpr u64 thread_stack_max = 2 * 1024 * 1024, thread_tls_max = 0x120000;
inline constexpr u64 thread_deadline_infinite = ~u64{0}, thread_tick_ns = 10000000;
enum class process_exit_mode : u64 { stop_peers = 0, cleanup_window = 1 };
inline constexpr u64 process_exit_cleanup_max_ns = 30000000000ull;
inline constexpr i64 thread_error_address = -11, thread_error_busy = -12;
inline constexpr i64 thread_error_timeout = -13, thread_value_changed = -14;
inline constexpr i64 thread_error_not_found = -15, thread_error_deadlock = -16;
inline constexpr i64 thread_error_memory = -17, thread_error_unsupported = -18;

struct thread_header { u32 version; u32 size; u64 reserved; };
struct thread_capacity_request { thread_header header; u32 limit; u32 reserved; };
struct process_exit_cleanup_request {
    thread_header header;
    u64 deadline_ns;
    i32 timeout_status;
    u32 reserved;
};
struct thread_prepare_request { thread_header header; u64 stack_bytes; u64 tls_bytes; u64 flags; };
struct thread_reservation {
    thread_header header;
    u64 tid, stack_bottom, stack_top, tls_begin, tls_end;
};
struct thread_start_request {
    thread_header header;
    u64 tid, entry, argument, stack, thread_pointer;
};
struct thread_info {
    thread_header header;
    u64 pid, tid, stack_bottom, stack_top, thread_pointer;
};
// Explicit extensions: sys41 second=1; sys44 third=&options. Zero retains v1.
inline constexpr u64 thread_info_cpu_time = 1;
struct thread_cpu_time {
    thread_header header;
    u64 tid, user_ns, system_ns, elapsed_ns, resolution_ns;
};
enum class thread_join_mode : u64 { try_wait = 1, deadline = 2 };
struct thread_join_options {
    thread_header header;
    u64 deadline_ns;
    thread_join_mode mode;
};
struct thread_wait_request { thread_header header; u64 address; u64 deadline_ns; u32 expected; u32 reserved; };
struct thread_stats {
    thread_header header;
    u32 processes, threads, reserved, waiting, results, free_pages;
    u32 process_user_pages, process_kernel_stack_pages;
};
inline constexpr u64 thread_flag_detached = 1;
static_assert(sizeof(thread_header) == 16 && sizeof(thread_prepare_request) == 40);
static_assert(sizeof(thread_capacity_request) == 24);
static_assert(sizeof(process_exit_cleanup_request) == 32);
static_assert(sizeof(thread_reservation) == 56 && sizeof(thread_start_request) == 56);
static_assert(sizeof(thread_info) == 56 && sizeof(thread_wait_request) == 40);
static_assert(sizeof(thread_cpu_time) == 56 && sizeof(thread_join_options) == 32);
static_assert(sizeof(thread_stats) == 48);
}
