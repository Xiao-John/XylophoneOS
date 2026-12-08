// SPDX-License-Identifier: Apache-2.0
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
                             context_abort = 14, context_finish = 15 };
enum class result : i64 { ok = 0, unsupported = -1, shape = -2, address = -3,
                         denied = -4, stale = -5, state = -6, resources = -7,
                         again = -8, timeout = -9 };
inline constexpr u32 query_extended = 1, feature_controlled_memory = 1u << 1;
inline constexpr u32 bind_contexts = 1, feature_contexts = 1u << 2, context_limit = 128;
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
