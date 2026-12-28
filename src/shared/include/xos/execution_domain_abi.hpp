// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#pragma once
#include <xos/abi_types.hpp>

namespace xos { inline constexpr u64 sys_execution_domain = 128; }

namespace xos::execution_domain {
// Callable version-1 interface; query before binding.
inline constexpr u32 version = 1, profile_x86_64 = 1;
inline constexpr u32 bindings_system = 16, bindings_per_broker = 8;
inline constexpr u64 copy_limit = 4096, request_copy_limit = 65536;
inline constexpr u64 timeout_limit_ns = 30000000000ull;
enum class operation : u32 { query = 0, bind = 1, confirm = 2, receive = 3,
                             copy = 4, complete = 5, revoke = 6, page_map = 7,
                             page_protect = 8, page_remove = 9, thread_pointer = 10,
                             query_contexts = 11, context_prepare = 12, context_start = 13,
                             context_abort = 14, context_finish = 15,
                             query_waits = 16, context_park = 17, context_wake = 18,
                             word_atomic = 19, wait_activity = 20,
                             query_frames = 21, context_snapshot = 22, context_restore = 23,
                             query_interrupts = 24, context_interrupt = 25, receive_interrupts = 26,
                             query_deadlines = 27, context_delay = 28,
                             query_updates = 29, word_update_wake = 30,
                             query_shared_pages = 31, backing_create = 32,
                             page_share = 33, backing_release = 34,
                             query_processes = 35, process_clone = 36, process_wait = 37,
                             query_images = 38, process_replace = 39,
                             query_process_views = 40, process_view = 41 };
enum class result : i64 { ok = 0, unsupported = -1, shape = -2, address = -3,
                         denied = -4, stale = -5, state = -6, resources = -7,
                         again = -8, timeout = -9 };
inline constexpr u32 query_extended = 1, feature_controlled_memory = 1u << 1;
inline constexpr u32 bind_contexts = 1, feature_contexts = 1u << 2, context_limit = 128;
inline constexpr u32 feature_waits = 1u << 3;
inline constexpr u32 feature_frames = 1u << 4, frame_mxcsr_mask = 0xffbf;
inline constexpr u32 feature_interrupts = 1u << 5, feature_deadlines = 1u << 6;
inline constexpr u32 feature_updates = 1u << 7;
inline constexpr u32 feature_shared_pages = 1u << 8, share_writable = 1;
inline constexpr u32 feature_initial_none = 1u << 9, map_initial_none = 1;
inline constexpr u32 feature_processes = 1u << 10, bind_process_child = 2;
inline constexpr u32 feature_images = 1u << 11, bind_image = 4;
inline constexpr u32 feature_process_views = 1u << 12;
inline constexpr u32 view_batch_pages = 16, view_stack_alignment = 16;
inline constexpr u32 clone_batch_pages = 16;
enum class event_kind : u32 { syscall = 0, running = 1, word_wait = 2, deadline_wait = 3 };
inline constexpr u64 frame_rflags_allowed = 0x200cd5ull, frame_rflags_fixed = 0x202ull;
inline constexpr u32 word_load = 0, word_exchange = 1, word_compare_exchange = 2;
inline constexpr u64 deadline_infinite = ~u64{0};
struct alignas(8) update_seed {
    u32 version, size;
    u64 reserved, first, second;
    u32 expected, desired, first_count, second_count;
};
struct alignas(8) wait_seed {
    u32 version, size;
    u64 reserved, address, deadline_ns;
    u32 expected, flags;
    i64 wake_value, timeout_value, invalid_value;
};
struct alignas(8) context_seed {
    u32 version, size;
    u64 reserved, stack, thread_pointer, return_value;
};
inline constexpr u32 copy_write = 1, complete_exit = 1;
struct alignas(8) request {
    u32 version, size;
    u64 reserved;
    operation action;
    u32 flags;
    u64 binding, token, target_pid, broker_pid;
    u64 address, buffer, length, value, timeout_ns;
};
struct alignas(8) information {
    u32 version, size;
    u64 reserved;
    u32 profile, features;
    u32 bindings_system, bindings_per_broker;
    u64 copy_limit, request_copy_limit, timeout_limit_ns, reserved_tail;
};
struct alignas(8) information_contexts {
    information base;
    u32 contexts_system, contexts_per_target, requests_per_context, context_seed_bytes;
    u64 reserved[2];
};
struct alignas(8) information_waits {
    information_contexts base;
    u32 wait_seed_bytes, waits_per_context;
    u64 reserved;
};
struct alignas(16) information_frames {
    information_waits base;
    u32 frame_state_bytes, fxsave_bytes, mxcsr_mask, reserved;
};
struct alignas(16) information_interrupts {
    information_frames base;
    u32 event_bytes, interrupts_per_context;
    u64 reserved;
};
struct alignas(16) information_deadlines {
    information_interrupts base;
    u64 infinite;
    event_kind deadline_event;
    u32 reserved;
};
struct alignas(16) information_updates {
    information_deadlines base;
    u32 update_seed_bytes, queues_per_update;
    u64 reserved;
};
struct alignas(16) information_shared_pages {
    information_updates base;
    u32 page_bytes, view_flags;
    u64 reserved;
};
struct alignas(16) information_processes {
    information_shared_pages base;
    u32 clone_batch_pages, status_bytes;
    u64 reserved;
};
struct alignas(16) information_images {
    information_processes base;
    u32 entry_bytes, stage_flags;
    u64 reserved;
};
struct alignas(16) information_process_views {
    information_images base;
    u32 view_batch_pages, stack_alignment;
    u64 reserved;
};
// An explicit x86-64 user profile, independent of the kernel interrupt frame.
// fxsave contains canonical FXSAVE64 bytes, with reserved bytes zeroed.
struct alignas(16) frame_state {
    u32 version, size;
    u64 reserved;
    u32 profile, flags;
    u64 binding, token, target_pid, target_tid, image_generation;
    u64 rax, rbx, rcx, rdx, rsi, rdi, rbp, r8, r9, r10, r11, r12, r13, r14, r15;
    u64 instruction, stack, rflags, thread_pointer;
    u64 reserved_tail[5];
    u8 fxsave[512];
};
static_assert(sizeof(information_frames) == 128 && alignof(information_frames) == 16);
static_assert(__builtin_offsetof(information_frames, frame_state_bytes) == 112);
static_assert(sizeof(information_interrupts) == 144 && alignof(information_interrupts) == 16);
static_assert(__builtin_offsetof(information_interrupts, event_bytes) == 128);
static_assert(sizeof(information_deadlines) == 160 && alignof(information_deadlines) == 16);
static_assert(__builtin_offsetof(information_deadlines, infinite) == 144);
static_assert(__builtin_offsetof(information_deadlines, deadline_event) == 152);
static_assert(sizeof(information_updates) == 176 && alignof(information_updates) == 16);
static_assert(__builtin_offsetof(information_updates, update_seed_bytes) == 160);
static_assert(sizeof(information_shared_pages) == 192 && alignof(information_shared_pages) == 16);
static_assert(__builtin_offsetof(information_shared_pages, page_bytes) == 176);
static_assert(sizeof(information_processes) == 208 && alignof(information_processes) == 16);
static_assert(__builtin_offsetof(information_processes, clone_batch_pages) == 192);
static_assert(__builtin_offsetof(information_processes, status_bytes) == 196);
static_assert(sizeof(information_images) == 224 && alignof(information_images) == 16);
static_assert(__builtin_offsetof(information_images, entry_bytes) == 208);
static_assert(__builtin_offsetof(information_images, stage_flags) == 212);
static_assert(sizeof(information_process_views) == 240 && alignof(information_process_views) == 16);
static_assert(__builtin_offsetof(information_process_views, view_batch_pages) == 224);
static_assert(__builtin_offsetof(information_process_views, stack_alignment) == 228);
static_assert(__builtin_offsetof(information_process_views, reserved) == 232);
static_assert(sizeof(update_seed) == 48 && alignof(update_seed) == 8);
static_assert(__builtin_offsetof(update_seed, first) == 16 && __builtin_offsetof(update_seed, second) == 24);
static_assert(__builtin_offsetof(update_seed, expected) == 32 && __builtin_offsetof(update_seed, desired) == 36);
static_assert(__builtin_offsetof(update_seed, first_count) == 40 && __builtin_offsetof(update_seed, second_count) == 44);
static_assert(sizeof(frame_state) == 768 && alignof(frame_state) == 16);
static_assert(__builtin_offsetof(frame_state, binding) == 24);
static_assert(__builtin_offsetof(frame_state, rax) == 64);
static_assert(__builtin_offsetof(frame_state, instruction) == 184);
static_assert(__builtin_offsetof(frame_state, fxsave) == 256);
static_assert(sizeof(wait_seed) == 64 && alignof(wait_seed) == 8);
static_assert(__builtin_offsetof(wait_seed, expected) == 32);
static_assert(__builtin_offsetof(wait_seed, wake_value) == 40);
static_assert(sizeof(information_waits) == 112 && alignof(information_waits) == 8);
static_assert(__builtin_offsetof(information_waits, wait_seed_bytes) == 96);
static_assert(sizeof(context_seed) == 40 && alignof(context_seed) == 8);
static_assert(sizeof(information_contexts) == 96 && alignof(information_contexts) == 8);
static_assert(__builtin_offsetof(information_contexts, contexts_system) == 64);
static_assert(__builtin_offsetof(context_seed, stack) == 16);
struct alignas(8) event {
    u32 version, size;
    u64 reserved;
    u32 profile, reserved_profile;
    u64 binding, token, target_pid, target_tid, image_generation, number;
    u64 arguments[6];
    u64 deadline_ns;
};
struct alignas(8) interrupt_event {
    event base;
    event_kind kind;
    u32 reserved;
    u64 reserved_tail;
};
static_assert(sizeof(interrupt_event) == 144 && alignof(interrupt_event) == 8);
static_assert(__builtin_offsetof(interrupt_event, kind) == 128);
static_assert(sizeof(request) == 96 && alignof(request) == 8);
static_assert(__builtin_offsetof(request, action) == 16);
static_assert(__builtin_offsetof(request, binding) == 24);
static_assert(__builtin_offsetof(request, token) == 32);
static_assert(__builtin_offsetof(request, target_pid) == 40);
static_assert(__builtin_offsetof(request, broker_pid) == 48);
static_assert(__builtin_offsetof(request, address) == 56);
static_assert(__builtin_offsetof(request, buffer) == 64);
static_assert(__builtin_offsetof(request, length) == 72);
static_assert(__builtin_offsetof(request, value) == 80);
static_assert(__builtin_offsetof(request, timeout_ns) == 88);
static_assert(sizeof(information) == 64 && alignof(information) == 8);
static_assert(__builtin_offsetof(information, copy_limit) == 32);
static_assert(sizeof(event) == 128 && alignof(event) == 8);
static_assert(__builtin_offsetof(event, binding) == 24);
static_assert(__builtin_offsetof(event, number) == 64);
static_assert(__builtin_offsetof(event, arguments) == 72);
static_assert(__builtin_offsetof(event, deadline_ns) == 120);
}
