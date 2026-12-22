// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#pragma once
#include <xos/thread_abi.hpp>
#include "execution_domain.hpp"

namespace xos {
enum class thread_state : u32 { free, reserved, fresh, ready, running, blocked, dead };
enum class thread_wait_kind : u32 { none, process, join, word, sleep, exit_barrier, pipe_read, pipe_write, display, channel_read, channel_write, channel_many, irq_event, ipc_receive, ipc_send, ipc_accept, ipc_v1_call, ipc_v1_receive, ipc_v1_notification, ipc_v1_wait_set, device_irq, file_fault, execution_domain, execution_word, execution_activity };

// Owner-local wait identity. Object lookup/lifetime and arm/finish/close must
// be serialized by the scheduler; a remote queue does not supply that lock.
struct thread_wait_state {
    u64 generation = 0;
    u32 owner_cpu = 0;
    bool arm() {
        if (generation == ~u64{0}) return false;
        ++generation;
        return true;
    }
};

// No ISA state or kernel pointers in the shared lifecycle contract.
struct thread_lifetime {
    execution_request domain_request;
    thread_wait_state scheduler_wait;
    u64 tid;
    thread_state state;
    thread_wait_kind wait_kind;
    bool detached;
    bool leaving;
    bool reaped;
    bool main;
    u64 joiner;
    u64 result;
    u64 wait_target;
    u64 wait_buffer;
    u64 deadline_ns;
    u64 wait_order;
    u64 stack_bottom;
    u64 stack_top;
    u64 tls_begin;
    u64 tls_end;
};
inline bool thread_has_user_work(const thread_lifetime& thread) {
    return thread.state != thread_state::free && thread.state != thread_state::reserved &&
           thread.state != thread_state::dead && !thread.leaving;
}
inline bool thread_deadline_reached(u64 now, u64 deadline) {
    return deadline != thread_deadline_infinite && now >= deadline;
}
}
