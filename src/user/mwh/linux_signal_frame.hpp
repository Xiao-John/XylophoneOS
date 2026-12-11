// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "linux_threads.hpp"

namespace xos::mwh {

struct signal_frame_location {
    u64 base;
};

// The caller supplies the snapshot with the completed syscall's return value.
// Success prepares the replacement state for entry to the signal handler.
bool write_signal_frame(target_copy copy, execution_domain::frame_state& state,
                        u64 handler, u64 restorer, u32 signal, i32 code,
                        u64 old_mask, signal_frame_location& location);

// The caller supplies the new snapshot and this thread's innermost frame.
// Success translates user context edits while retaining the current token and FS.
bool read_signal_frame(target_copy copy, execution_domain::frame_state& state,
                       signal_frame_location location, u64& restored_mask);

}
