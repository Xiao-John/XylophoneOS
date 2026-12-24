// SPDX-License-Identifier: MIT AND Apache-2.0
// Historical MIT base and pre-migration Apache-2.0 grants are retained.
#pragma once
#include <xos/abi_types.hpp>
#include <xos/pipe_capacity.h>
#include <xos/resource_limits.h>

namespace xos {
// Internal E04 ABI; rebuild kernel and SDK together. No Linux ABI promise.
inline constexpr u64 sys_handle_write = 11, sys_handle_read = 12, sys_handle_close = 13;
inline constexpr u64 sys_image_info = 14, sys_image_read = 15;
inline constexpr u64 sys_process_create = 16, sys_process_map = 17;
inline constexpr u64 sys_process_start = 18, sys_process_abort = 19;
inline constexpr u64 sys_process_wait = 20, sys_process_stats = 21;
inline constexpr u64 process_stats_limits = XOS_RESOURCE_LIMITS_MODE;
using resource_limits = ::xos_resource_limits;
// sys20 flags: legacy exact-PID blocking/nonblocking remain 0/1.
// wait_any is an explicit extension and requires target PID zero.
inline constexpr u64 process_wait_nonblocking = 1, process_wait_any = 2;
inline constexpr u64 sys_ipc_handles = 22;
inline constexpr u64 sys_block_read = 23, sys_block_write = 24;
inline constexpr u64 sys_block_sync = 25, sys_block_info = 26;
inline constexpr u64 sys_file_session = 27;
inline constexpr u64 sys_process_grant = 28, sys_heap_break = 29;
inline constexpr u64 sys_pipe_create = 30, sys_pipe_read = 31;
inline constexpr u64 sys_pipe_write = 32, sys_pipe_close = 33;
// PID=0 queries own route (fd in arg2, arg3=0): 1 console, 0 pipe.
inline constexpr u64 sys_process_stdio = 34;
inline constexpr u64 sys_process_tls = 35;
// arg3 explicitly selects the owner-building child or the calling thread.
// current_thread requires arg1 == own PID and a mapped, writable arg2 TCB.
enum class process_tls_mode : u64 { building_child = 0, current_thread = 1 };
inline constexpr u64 sys_debug_trace = 36;
inline constexpr u64 sys_process_delegate = 37;
inline constexpr u64 sys_boot_payload = 53;
inline constexpr u64 sys_process_guard = 62;
// Fill up to 256 user bytes from the architecture secure random instruction.
inline constexpr u64 sys_random_bytes = 63;
inline constexpr i64 random_error_io = -5, random_error_fault = -14;
inline constexpr i64 random_error_invalid = -22, random_error_unsupported = -38;
// Returns UTC nanoseconds since Unix epoch; -5 means the PC RTC was invalid.
inline constexpr u64 sys_clock_realtime = 64;
inline constexpr i64 realtime_error_io = -5;
enum class process_guard_action : u64 { query = 0, begin = 1, end = 2, rearm = 3 };
struct process_guard_info { u64 owner_pid; u64 worker_pid; };
inline constexpr i64 process_error_busy = -11;
// Atomic readiness wait; arg2=minimum write bytes (0 means 1), read waits
// require arg2=0. arg3=0 preserves the original pipe/console behavior;
// otherwise it is an absolute monotonic-nanosecond deadline, with UINT64_MAX
// denoting infinity. Console routes remain unsupported by this wait.
inline constexpr u64 sys_pipe_wait = 54;
// Opt in via bit63 of the handle on sys11/sys32. Unflagged writes retain
// the existing nonblocking/short-write ABI; atomic writes are <=4096 bytes.
inline constexpr u64 pipe_write_atomic_flag = u64{1} << 63;
inline constexpr u64 sys_process_foreground = 55, sys_process_cancel = 56;
// Unstarted private-memory snapshot, authenticated files clone, then commit.
inline constexpr u64 sys_process_fork_prepare = 57, sys_process_fork_commit = 58;
inline constexpr u64 sys_process_fork_files = 59;
// These endpoint pairs and published names are revoked on successful exec;
// failed exec preserves them. Explicit sys81 channel inheritance is separate.
inline constexpr u64 sys_ipc_endpoint = 84, sys_ipc_wait = 85, sys_ipc_name = 86;
// sys84 create and sys86 connect share the authenticated owner's pair budget.
// Pending and accepted pairs both count until either peer closes or is revoked.
inline constexpr u32 ipc_max_owned_channels = 4, ipc_max_owned_names = 2;
// C3: prepare an unstarted replacement (same signature as create, mask=0),
// then commit(entry, depth_mode): 0 retains depth; n>0 requests depth n-1,
// which must be strictly smaller than current authority.
inline constexpr u64 sys_process_exec_commit = 60, sys_process_exec_prepare = 61;
// Explicit generic-channel inheritance on exec; absent flag keeps legacy close-all.
inline constexpr u64 exec_preserve_channels_flag = u64{1} << 32;
inline constexpr u32 exec_preserve_channels_max = 4;
// Exclusive byte-stream read authority. fd currently identifies console input.
inline constexpr u64 sys_stream_lease = 80;
enum class stream_lease_action : u64 { claim = 0, delegate = 1, reclaim = 2, query = 3 };
inline constexpr u64 sys_channel = 81;
inline constexpr u64 sys_pio_grant = 82;
inline constexpr u64 sys_irq_event = 83;
// SL1 shell_launch: identity-carried create authority, separate from
// legacy spawn_depth delegation (contracts/shell_launch.md §3).
// mode: 0 clear, 1 set, 2 copy from caller, 3 query (returns 0/1 in result).
inline constexpr u64 sys_process_authority = 87;
inline constexpr u64 sys_process_cpu_time = 89;
inline constexpr i64 process_cpu_time_unavailable = -19;
// Own process and current thread only. Child totals become visible once their
// completion is consumed; elapsed_ns is the independent monotonic clock.
struct process_cpu_time {
    u32 version, size;
    u64 user_ns, system_ns, child_user_ns, child_system_ns;
    u64 thread_user_ns, thread_system_ns, elapsed_ns, resolution_ns;
};
static_assert(sizeof(process_cpu_time) == 72);
enum class process_authority_mode : u64 {
    clear = 0, set = 1, copy_from_caller = 2, query = 3,
    budget_set = 4, budget_query = 5
};
enum class irq_event_action : u64 { bind = 0, wait = 1, ack = 2, close = 3 };
enum class pio_grant_action : u64 {
    grant = 0, revoke = 1, query = 2, controller = 3, recover = 4,
    release = 5, delegate = 6, speaker_prepare = 7
};
inline constexpr u64 pio_resource_com1 = 1;
inline constexpr u64 pio_resource_pc_speaker = 2;
enum class channel_action : u64 {
    create = 0, enumerate = 1, close = 2, wait = 3, wait_many = 4,
    fork_pair = 5, verify_fork_pair = 6, create_extended = 7
};
inline constexpr u32 channel_version = 1, channel_send = 1, channel_receive = 2;
inline constexpr u32 channel_wait_many_max = 4;
struct channel_wait_many_request { u32 version, size, count, reserved; u32 handles[channel_wait_many_max]; };
static_assert(sizeof(channel_wait_many_request) == 32);
struct channel_create {
    u32 version, size;
    u64 sender_pid, receiver_pid;
    u32 capacity, reserved;
};
struct channel_info {
    u32 version, size, handle, rights;
    u64 peer_pid, controller_pid;
};
struct channel_fork_pair {
    u32 version, size;
    u64 child_pid;
    u32 source_send, source_receive;
    u32 child_send, child_receive;
};
static_assert(sizeof(channel_fork_pair) == 32);
struct channel_fork_verification {
    u32 version, size;
    u32 source_incoming, source_outgoing, child_incoming, child_outgoing;
    u64 child_pid;
};
static_assert(sizeof(channel_fork_verification) == 32);
static_assert(sizeof(channel_create) == 32 && sizeof(channel_info) == 32);
inline constexpr u32 process_fork_depth_max = 3;
inline constexpr u32 process_pipeline_max = 4;
struct process_foreground {
    u32 version, size, count, reserved;
    u64 pids[process_pipeline_max];
};
static_assert(sizeof(process_foreground) == 48);
inline constexpr i64 block_error_no_device = -1, block_error_invalid = -2;
inline constexpr i64 block_error_io = -3, block_error_timeout = -4;
inline constexpr i64 block_error_denied = -5;
inline constexpr i64 process_error_invalid = -2, process_error_denied = -1;
inline constexpr i64 process_error_resources = -5, process_error_state = -6;
inline constexpr i64 process_error_would_block = -3;
inline constexpr i64 process_error_delegation = -10;
inline constexpr i64 pipe_error_broken = -7;
inline constexpr u64 process_user_begin = 0x40000000, process_user_end = 0x80000000;
inline constexpr u64 process_stack_top = process_user_end;
inline constexpr u32 process_stack_pages = 32, process_startup_pages = 4;
inline constexpr u32 process_reserved_pages = process_stack_pages + process_startup_pages;
inline constexpr u64 process_startup_begin = process_stack_top - process_startup_pages * 4096ull;
inline constexpr u64 process_stack_bottom = process_startup_begin - process_stack_pages * 4096ull;
inline constexpr u64 process_stack_guard = process_stack_bottom - 4096;
inline constexpr u64 process_image_end = process_stack_guard;
inline constexpr u64 process_heap_begin = 0x60000000, process_heap_end = 0x70000000;
// Private static-TLS allocation arena, distinct from ELF LOADs and the heap.
inline constexpr u64 process_tls_begin = 0x5fe00000, process_tls_end = process_heap_begin;
inline constexpr u64 process_tls_max_bytes = 0x100000, process_tls_max_alignment = 65536;
inline constexpr u32 process_max_pages = 65536, process_max_args = 64;
inline constexpr u32 process_max_arg_bytes = 256;
inline constexpr u32 process_max_exec_arg_bytes = 4096;
inline constexpr u64 exec_image_abi_magic = 0x3349424143455858ull;
inline constexpr u32 process_max_spawn_depth = 3;
// The sys34 v1 request and per-process references remain fixed at 16.
// This is the system-wide object bound, not a per-process promise.
inline constexpr u32 process_max_pipe_refs = XOS_NATIVE_PIPE_REFERENCE_CAPACITY;
inline constexpr u32 process_max_pipes = XOS_SYSTEM_PIPE_CAPACITY;
static_assert(process_max_pipes <= 256); // Kernel-private pipe slot is u8.
// sys34 arg2 explicitly selects atomic private pipe-reference transfer to an
// owned ordinary building child. Legacy stdio routing arg2=0..2 is unchanged.
inline constexpr u64 process_pipe_transfer_mode = u64{1} << 63;
struct process_pipe_transfer_entry { u32 source, target; };
struct process_pipe_transfer {
    u32 version, size, count, reserved;
    process_pipe_transfer_entry entries[process_max_pipe_refs];
};
static_assert(sizeof(process_pipe_transfer_entry) == 8);
static_assert(sizeof(process_pipe_transfer) == 144);
inline constexpr u32 process_pipe_bytes = 4096;
inline constexpr u32 process_pipe_token_min = 65536;
inline constexpr u64 process_stdio_close = ~u64{0};
inline constexpr u64 startup_magic = 0x3154524154535358;
inline constexpr u32 map_read = 4, map_write = 2, map_execute = 1;

struct image_info { u64 size; char name[16]; };
struct image_read_request { u64 offset; u64 destination; u64 length; };
struct process_page { u64 address; u64 source; u32 length; u32 permissions; };
struct process_entry { u64 entry; u64 stack; u64 startup; };
struct process_exec_channel_entry {
    process_entry entry;
    u32 version, size, count, reserved;
    u32 channels[exec_preserve_channels_max];
};
static_assert(sizeof(process_exec_channel_entry) == 56);
struct startup_info {
    u64 magic;
    u32 version;
    u32 size;
    u32 argc;
    u32 handle_count;
    u64 argv;
    u32 handles[3];
    u32 reserved;
};
enum class process_outcome : u32 { exited = 1, faulted = 2, killed = 3 };
struct process_status {
    u32 version;
    process_outcome outcome;
    u64 pid;
    i64 code;
    u64 vector;
    u64 address;
    u64 instruction;
};
struct process_stats { u32 free_pages; u32 tasks; u32 completions; u32 reserved; };
// parent_pid is kernel-authenticated creator identity; the files service uses
// it to authorize handle transfer instead of trusting a caller-supplied PID.
struct file_session_info { u64 pid; u64 parent_pid; u32 request_handle; u32 response_handle; };
struct pipe_handles { u32 read_token; u32 write_token; };
// sys54 optional query mode; old wait byte counts 0..4096 stay unchanged.
inline constexpr u64 pipe_wait_query_mode = u64{1} << 63;
inline constexpr u32 pipe_status_version = 1;
inline constexpr u32 pipe_status_read_end = 1, pipe_status_write_end = 2, pipe_status_peer_closed = 4;
struct pipe_status_snapshot {
    u32 version, size, readable, writable, flags, reserved;
    u64 reserved2;
};
static_assert(sizeof(pipe_status_snapshot) == 32);
enum class ipc_endpoint_action : u64 { create = 0, revoke = 1, query_peer = 2, close = 3, query_peer_budget = 4 };
// file_reply_until uses a nonzero absolute monotonic nanosecond deadline in
// arg3 and is limited to the current process's authenticated file reply route.
enum class ipc_wait_mode : u64 {
    receive = 0, send = 1, try_receive = 2, try_send = 3, file_reply_until = 4,
    // Generic endpoints only; arg3 is an absolute monotonic-nanosecond deadline.
    // Readiness wins over an expired deadline; zero is an immediate check.
    receive_until = 5, send_until = 6,
};
enum class ipc_name_action : u64 { publish = 0, unpublish = 1, connect = 2, accept = 3, wait_accept = 4 };
struct ipc_channel { u32 send; u32 receive; };
inline constexpr i64 ipc_error_full = -4, ipc_error_broken = -7;
inline constexpr i64 ipc_error_name_not_found = -2;
static_assert(sizeof(process_page) == 24 && sizeof(process_entry) == 24);
static_assert(sizeof(startup_info) == 48 && sizeof(process_status) == 48);
static_assert(sizeof(file_session_info) == 24);
static_assert(sizeof(pipe_handles) == 8);
static_assert(sizeof(ipc_channel) == 8);
}
