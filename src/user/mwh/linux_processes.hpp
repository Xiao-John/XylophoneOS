// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#pragma once
#include "linux_identity.hpp"
#include <xos/process_abi.hpp>

namespace xos::mwh {
struct linux_fork_options {
    bool set_tid, clear_tid;
    u64 child_tid;
};
inline i64 decode_linux_fork(u64 number, const u64* args, linux_fork_options& options) {
    options = {};
    if (number == 57) return 0;
    constexpr u64 child_settid = 0x1000000, child_cleartid = 0x200000;
    if (number != 56 || (args[0] & ~(child_settid | child_cleartid)) != 17 || args[1]) return -22;
    options = {(args[0] & child_settid) != 0, (args[0] & child_cleartid) != 0, args[3]};
    return 0;
}
struct linux_wait_options {
    i32 selector;
    bool nohang;
    u64 address;
    bool matches(u32 pid) const { return pid && (selector == -1 || static_cast<u32>(selector) == pid); }
};
inline i64 decode_linux_wait(const u64* args, linux_wait_options& options) {
    const auto selector = static_cast<i32>(args[0]);
    const auto flags = static_cast<u32>(args[2]);
    if (flags & ~1u) return -22;
    if (args[3] || (!selector || selector < -1)) return -95;
    options = {selector, (flags & 1) != 0, args[1]};
    return 0;
}
// A Linux signal termination and exit(128 + signal) can have the same
// native code. The broker records which transition actually occurred.
inline u32 linux_wait_status(const process_status& status, u32 signal) {
    if (status.outcome == process_outcome::exited)
        return signal ? signal : (static_cast<u32>(status.code) & 255) << 8;
    if (status.outcome == process_outcome::killed) return 9;
    switch (status.vector) {
    case 0: case 16: case 19: return 8;
    case 1: case 3: return 5;
    case 6: return 4;
    case 17: return 7;
    default: return 11;
    }
}
} // namespace xos::mwh
