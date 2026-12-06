// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <xos/terminal_abi.hpp>
#include <xos/spawn.hpp>

namespace xos::terminal {
// A single-owner application client; callers serialize access. Identities are
// expected values supplied by the trusted launcher and verified by the kernel.
struct client {
    u32 send_handle = 0, receive_handle = 0;
    u64 controller_pid = 0, service_pid = 0, next_sequence = 1;
    // One accepted read-only readiness request may outlive a mixed wait.
    // Its response is drained before any subsequent ordinary exchange.
    u64 readiness_sequence = 0;
};
i64 connect(client& session, u64 controller_pid, u64 service_pid);
i64 connect_startup(client& session, const startup_info* startup);
// Register a kernel-derived pair before committing the corresponding fork.
// On any error the caller must abort the unstarted child; transport failure
// may mean the service already processed the request.
i64 register_fork(client& session, const channel_fork_pair& pair);
// Both transport waits share one absolute monotonic deadline.
i64 register_fork_until(client& session, const channel_fork_pair& pair, u64 deadline_ns);
i64 get_mode(client& session, mode& value);
i64 set_mode(client& session, const mode& value, mode_action action = mode_action::now);
i64 drain(client& session);
i64 flush_input(client& session);
// May return zero for an empty nonblocking/timed read, not EOF.
i64 read_mode(client& session, void* data, u32 length);
i64 read_until(client& session, void* data, u32 length, u64 deadline_ns);
i64 wait_readable(client& session, u64 deadline_ns);
// Try send/receive once without a channel wait. Zero means a complete matching
// reply in readiness (1 ready, 0/timeout empty, or a service error); would-block
// means no reply yet. An accepted query keeps its sequence until drained.
i64 probe_readable(client& session, i64& readiness);
// Ordinary I/O/fork/exec can synchronize the shared response channel first.
// Timeout preserves the pending read-only request; it is never replayed.
i64 settle_readiness(client& session, u64 deadline_ns);
i64 write_until(client& session, const void* data, u32 length, u64 deadline_ns);
void close(client& session);
}
