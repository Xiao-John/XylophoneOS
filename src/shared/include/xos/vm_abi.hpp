// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <xos/abi_types.hpp>

namespace xos {
inline constexpr u64 sys_vm = 67;
inline constexpr u32 vm_abi_version = 1;
inline constexpr u64 vm_page_size = 4096;
inline constexpr u64 vm_arena_begin = 0x100000000000ull;
inline constexpr u64 vm_arena_end = 0x200000000000ull;
enum class vm_operation : u32 {
    info = 0, reserve = 1, commit = 2, protect = 3, decommit = 4, unmap = 5, capacity = 6,
    demand_zero = 7, map_pager = 8, unmap_pager = 9, map_pager_shared = 10,
    map_pager_private = 11
};
enum class vm_protection : u32 { none = 0, read = 1, read_write = 3, read_execute = 5 };
inline constexpr u32 vm_exact_nonreplace = 1;
inline constexpr i64 vm_error_invalid = -1, vm_error_address = -2, vm_error_denied = -3;
inline constexpr i64 vm_error_resources = -4, vm_error_busy = -5, vm_error_unmapped = -6;
inline constexpr i64 vm_error_collision = -7, vm_error_closing = -8;
struct vm_request {
    u32 version, size, operation, flags;
    u64 address, length, alignment;
    u32 protection, reserved0;
    u64 reserved1, reserved2;
};
static_assert(sizeof(vm_request) == 64);
struct vm_pager_request {
    u32 version, size, operation, flags;
    u64 address, length, endpoint_handle, backing_cookie, fault_timeout_ns, reserved;
};
static_assert(sizeof(vm_pager_request) == 64 && alignof(vm_pager_request) == 8);
// operation=capacity: address is an eight-byte-aligned output pointer,
// length is sizeof(vm_capacity_info), all other operation fields are zero.
// Limits are build admission policy, not physical page credit or guarantees.
struct vm_capacity_info {
    u32 version, size;
    u32 anonymous_limit, anonymous_used, other_limit, other_used;
    u64 page_size, arena_begin, arena_end;
    u64 maximum_reservation, maximum_reserved, maximum_alignment, maximum_page_batch;
    u64 anonymous_reserved_bytes, anonymous_committed_bytes;
    u64 other_reserved_bytes, other_committed_bytes;
    u64 map_storage_bytes, reserved;
};
static_assert(sizeof(vm_capacity_info) == 128);
}
