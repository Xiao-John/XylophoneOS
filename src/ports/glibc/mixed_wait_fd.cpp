// SPDX-License-Identifier: Apache-2.0
#include <errno.h>
#include <xos/mixed_wait_fd.hpp>
#include "sysdeps/xos/xos_file_runtime.h"
#include "sysdeps/xos/xos_terminal_runtime.h"
extern "C" {
#include "sysdeps/xos/xos_net2_socket.h"
}

namespace xos::mixed_wait {
i64 add_descriptor(context& wait, int descriptor, short events, u64& registration) {
    registration = 0;
    if (descriptor < 0) return -EBADF;
    if (events & ~(POLLIN | POLLOUT | POLLERR | POLLHUP | POLLNVAL)) return -EOPNOTSUPP;
    wait.lock();
    if (!wait.owned()) { wait.unlock(); return -EPERM; }
    if (!wait.opened_ || wait.active()) { wait.unlock(); return -EBUSY; }
    context::source* available = nullptr;
    for (auto& item : wait.sources_) {
        if (!item.registration && !available) available = &item;
        if (item.registration && item.kind == source_kind::descriptor && item.descriptor == descriptor)
            { wait.unlock(); return -EINVAL; }
    }
    if (!available || !wait.next_registration_) { wait.unlock(); return -ENOSPC; }
    xos_file_lease lease{};
    const i64 failure = __xos_file_poll_lease_acquire(descriptor, &lease);
    if (failure) { wait.unlock(); return failure; }
    if (lease.kind != xos_file_kind_file && lease.kind != xos_file_kind_pipe_read &&
        lease.kind != xos_file_kind_pipe_write && lease.kind != xos_file_kind_socket &&
        lease.kind != xos_file_kind_kernel && lease.kind != xos_file_kind_terminal) {
        __xos_file_poll_lease_release(&lease);
        wait.unlock(); return -EOPNOTSUPP;
    }
    if (lease.kind == xos_file_kind_terminal && (events & POLLOUT)) {
        __xos_file_poll_lease_release(&lease);
        wait.unlock(); return -EOPNOTSUPP;
    }
    context::source candidate{};
    candidate.kind = source_kind::descriptor; candidate.descriptor = descriptor;
    candidate.object = lease.object; candidate.descriptor_kind = lease.kind;
    candidate.handle = lease.handle; candidate.flags = lease.flags; candidate.requested = events;
    candidate.probe = context::probe_descriptor; candidate.release = context::release_descriptor;
    candidate.begin = context::begin_descriptor;
    event observed{};
    // Terminal support is explicit and read-only. Admission must not leave an
    // asynchronous request behind before a wait has actually started.
    const i64 probed = lease.kind == xos_file_kind_terminal ? 0 : context::probe_descriptor(candidate, 0, observed);
    if (probed < 0 || candidate.closed) {
        context::release_descriptor(candidate);
        wait.unlock(); return candidate.closed ? -EBADF : probed;
    }
    registration = candidate.registration = wait.next_registration_++;
    *available = candidate;
    wait.unlock(); return 0;
}

void context::begin_descriptor(source& item) {
    if (item.descriptor_kind == xos_file_kind_terminal) {
        item.probe_floor = __xos_terminal_readiness_epoch();
        item.probe_seen = 0;
    }
}

i64 context::probe_descriptor(source& item, u64 entered, event& output) {
    xos_file_lease lease{item.object, item.descriptor_kind, item.handle, item.flags};
    const i64 before = __xos_file_poll_lease_current(item.descriptor, &lease);
    short observed = 0;
    i64 failure = before;
    if (!failure) {
        if (lease.kind == xos_file_kind_terminal) {
            xos_u64 seen = item.probe_seen;
            const i64 ready = __xos_terminal_poll_readable(item.probe_floor, &seen);
            item.probe_seen = seen;
            failure = ready < 0 ? ready : 0;
            if (ready > 0 && (item.requested & POLLIN)) observed = POLLIN;
        } else failure = __xos_net2_poll_description(&lease, item.requested, &observed, entered);
        // A successful observation is also allowed to race close/reuse. Never
        // attach it, or an unavailable result, to a replacement description.
        const i64 after = __xos_file_poll_lease_current(item.descriptor, &lease);
        if (after) { failure = after; observed = 0; }
    }
    if (failure == -EBADF) {
        failure = 0; observed = POLLNVAL;
        item.closed = true; item.value = POLLNVAL; // A retired registration cannot revive through dup.
    }
    if (failure == -EAGAIN) {
        item.probe_error = failure; return probe_unknown;
    }
    if (failure) return failure;
    if (!observed) return 0;
    output = {item.registration, event_kind::descriptor_ready, static_cast<u64>(static_cast<unsigned short>(observed))};
    return 1;
}

void context::release_descriptor(source& item) {
    xos_file_lease lease{item.object, item.descriptor_kind, item.handle, item.flags};
    __xos_file_poll_lease_release(&lease);
    item.object = -1;
}
}
