// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#pragma once
#include "linux_threads.hpp"

namespace xos::mwh {

inline constexpr u32 stack_onstack = 1, stack_disabled = 2, stack_autodisarm = 1u << 31;

// Linux x86-64 stack_t. The on-stack query uses the interrupted user RSP.
struct signal_stack {
    u64 address;
    u32 flags, padding;
    u64 size;

    bool contains(u64 sp) const;
    signal_stack query(u64 sp) const;
    i64 configure(signal_stack requested, u64 sp);
};
static_assert(sizeof(signal_stack) == 24 && __builtin_offsetof(signal_stack, size) == 16);
inline constexpr signal_stack disabled_stack{0, stack_disabled, 0, 0};

struct signal_delivery {
    u64 handler, restorer, old_mask;
    u32 number;
    i32 code;
    bool onstack;
};

struct signal_frame_location {
    u64 base;
    // Physical bounds survive SS_AUTODISARM for nested frame placement.
    signal_stack bounds;
};

// The caller supplies the snapshot with the completed syscall's return value.
// Success prepares the replacement state for entry to the signal handler.
bool write_signal_frame(target_copy copy, execution_domain::frame_state& state,
                        const signal_delivery& delivery, const signal_stack& alternate,
                        const signal_stack& active_bounds, signal_frame_location& location);

// The caller supplies the new snapshot and this thread's innermost frame.
// Success translates user context edits while retaining the current token and FS.
bool read_signal_frame(target_copy copy, execution_domain::frame_state& state,
                       const signal_frame_location& location, u64& restored_mask,
                       signal_stack& alternate);

}
