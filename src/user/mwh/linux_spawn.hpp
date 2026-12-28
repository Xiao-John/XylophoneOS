// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#pragma once
#include <xos/abi_types.hpp>

namespace xos::mwh {
// glibc's x86-64 posix_spawn helper uses just VM | VFORK | SIGCHLD.
// The two processes have distinct descriptor tables and signal actions.
inline constexpr u64 spawn_clone_flags = 0x100 | 0x4000 | 17;
inline constexpr bool spawn_clone(u64 number, const u64* args) {
    return number == 56 && args[0] == spawn_clone_flags;
}
inline constexpr bool spawn_stack_valid(u64 stack) {
    return stack >= 0x40000010 && stack <= 0x80000000 && !(stack & 15);
}
inline constexpr bool spawn_helper_call(u64 number) {
    // op41 shares the current resident pages. No VM changes, thread
    // creation, indefinite I/O or extra processes before exec or exit.
    switch (number) {
    case 3: case 33: case 72: case 257: // close, dup2, fcntl, openat
    case 13: case 14:                  // rt_sigaction, rt_sigprocmask
    case 39: case 110: case 186:       // getpid, getppid, gettid
    case 59: case 60: case 231:        // execve, exit, exit_group
    case 302:                          // prlimit64 for descriptor bounds
        return true;
    default:
        return false;
    }
}
struct linux_spawn_wait {
    u64 parent_tid;
    u32 child_pid;
    bool released;

    bool holds(u32 pid) const { return child_pid && child_pid == pid && !released; }
    bool can_resume(u64 tid) const { return released && parent_tid == tid && child_pid; }
};
} // namespace xos::mwh
