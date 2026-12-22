// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#pragma once
#include "linux_descriptors.hpp"
#include "linux_threads.hpp"

namespace xos::mwh {

class linux_epoll {
    // x86-64 Linux epoll_event is packed. Keep the opaque 64-bit data as
    // two words so the broker never has to dereference an unaligned u64.
    struct wire_event {
        u32 events, data_low, data_high;
    };
    static_assert(sizeof(wire_event) == 12 && __builtin_offsetof(wire_event, data_low) == 4);
    static constexpr u32 input = 0x001, output = 0x004, error = 0x008, hangup = 0x010;
    static constexpr u32 read_normal = 0x040, write_normal = 0x100, write_band = 0x200, read_hangup = 0x2000;
    static constexpr u32 pipe_events = read_normal | write_normal;
    static constexpr u32 socket_events = pipe_events | write_band | read_hangup;
    static constexpr u32 oneshot = 1u << 30, edge = 1u << 31;
    static constexpr u32 add = 1, remove = 2, modify = 3;

    // The broker's description pool has a fixed address. Watches own no
    // reference. A last close can recycle either cell, but never its identity.
    struct watch {
        const linux_description* queue;
        const linux_description* target;
        u32 queue_identity, target_identity, fd;
        wire_event event;
        bool disabled, pending;
        u32 observed;

        bool live() const {
            return queue && queue->identity == queue_identity && queue->is_epoll() &&
                   target->identity == target_identity &&
                   (target->is_eventfd() || target->is_socket() || target->is_pipe());
        }
        u32 levels() const {
            if (target->is_socket())
                return (event.events | error | hangup) & target->socket_ready();
            if (target->is_pipe())
                return (event.events | error | hangup) & target->pipe_ready();
            return event.events & ((target->readable() ? input : 0) | (target->writable() ? output : 0));
        }
        u32 available(const linux_description& owner) const {
            if (queue != &owner || disabled || ((event.events & edge) && !pending) || !live())
                return 0;
            return levels();
        }
        void arm(wire_event request) {
            event = request;
            disabled = false;
            observed = levels();
            pending = observed != 0;
        }
        // A scan discovers only newly ready bits. Actual peer I/O can also
        // notify an already ready stream, even if a prior edge was consumed.
        void refresh_endpoint(u32 notified = 0) {
            const u32 current = levels();
            if (!current)
                pending = false;
            else if (current & (~observed | notified))
                pending = true;
            observed = current;
        }
    };

public:
    static constexpr u32 limit = 256;
    static constexpr u32 max_events = 0x7fffffffu / sizeof(wire_event);

    void clear() {
        for (auto& item : watches_)
            item = {};
    }

    void prune() {
        for (auto& item : watches_) {
            if (!item.queue)
                continue;
            if (!item.live())
                item = {};
            else if (!item.target->is_eventfd() && !item.disabled && (item.event.events & edge))
                item.refresh_endpoint();
        }
    }

    i64 control(linux_descriptors& table, u32 epfd, u32 op, u32 fd, u64 event_address, target_copy copy) {
        if (op != add && op != remove && op != modify)
            return -22;
        wire_event request{};
        if (op != remove) {
            if (!copy || !event_address || event_address > ~u64{0} - sizeof(request) ||
                copy(event_address, &request, sizeof(request), false) != static_cast<i64>(sizeof(request)))
                return -14;
            if (request.events & ~(input | output | error | hangup | edge | oneshot | socket_events))
                return -22;
        }
        const auto* queue = table.get(epfd);
        const auto* target = table.get(fd);
        if (!queue || !target)
            return -9;
        if (!queue->is_epoll() || target == queue)
            return -22;
        if (target->is_epoll())
            return -95;
        if (!target->is_eventfd() && !target->is_socket() && !target->is_pipe())
            return -1;
        const u32 extra = target->is_socket() ? socket_events : target->is_pipe() ? pipe_events : 0;
        if (request.events & socket_events & ~extra)
            return -22;

        prune();
        watch* vacant = nullptr;
        for (auto& item : watches_) {
            if (!item.queue && !vacant)
                vacant = &item;
            if (item.queue != queue || item.target != target || item.fd != fd)
                continue;
            if (op == add)
                return -17;
            if (op == remove)
                item = {};
            else
                item.arm(request);
            return 0;
        }
        if (op != add)
            return -2;
        if (!vacant)
            return -28;
        *vacant = {queue, target, queue->identity, target->identity, fd, {}, false, false, 0};
        vacant->arm(request);
        return 0;
    }

    // Successful writes notify readers even if the counter was nonempty.
    // A semaphore read leaving a positive value only notifies writers.
    void changed(linux_description& counter, bool write) {
        const u32 notified = write ? input : output;
        for (auto& item : watches_) {
            if (item.target != &counter || item.disabled || !(item.event.events & edge) || !item.live())
                continue;
            const u32 current = item.levels();
            if (!current)
                item.pending = false;
            else if (current & notified)
                item.pending = true;
        }
    }

    void socket_changed(const linux_description& endpoint, bool write) {
        endpoint_changed(endpoint, write ? (input | read_normal) : (output | write_normal | write_band));
    }

    void pipe_changed(const linux_description& endpoint, bool write) {
        // A write may notify an already readable pipe. A read wakes ET
        // writers on the full-to-writable transition detected by refresh.
        endpoint_changed(endpoint, write ? (input | read_normal) : 0);
    }

    bool ready(const linux_description& queue) const {
        for (const auto& item : watches_)
            if (item.available(queue))
                return true;
        return false;
    }

    i64 collect(linux_description& queue, u64 output_address, u32 maximum, target_copy copy) {
        if (!queue.is_epoll() || !maximum || maximum > max_events)
            return -22;
        // Reject a noncanonical output span before an empty queue could
        // block. Mapping and write permissions are checked at each copy.
        if (output_address > (u64{1} << 47) - u64{maximum} * sizeof(wire_event))
            return -14;
        // A single pass visits each registration at most once. Commit the
        // cursor and consumption only after its complete event was copied.
        const u32 start = queue.epoll_cursor;
        u32 delivered = 0;
        for (u32 step = 0; step < limit && delivered < maximum; ++step) {
            const u32 index = (start + step) % limit;
            auto& item = watches_[index];
            const u32 events = item.available(queue);
            if (!events)
                continue;
            wire_event result{events, item.event.data_low, item.event.data_high};
            if (!copy || !output_address || output_address > ~u64{0} - sizeof(result) ||
                copy(output_address, &result, sizeof(result), true) != static_cast<i64>(sizeof(result)))
                return delivered ? static_cast<i64>(delivered) : -14;
            item.pending = false;
            item.disabled = (item.event.events & oneshot) != 0;
            queue.epoll_cursor = (index + 1) % limit;
            output_address += sizeof(result);
            ++delivered;
        }
        return delivered;
    }

private:
    void endpoint_changed(const linux_description& endpoint, u32 notified) {
        for (auto& item : watches_) {
            if (!item.queue || item.disabled || !(item.event.events & edge) || !item.live())
                continue;
            if (item.target == &endpoint)
                item.refresh_endpoint();
            else if (endpoint.is_pipe() ? endpoint.pipe_peer(*item.target) : endpoint.socket_peer(*item.target))
                item.refresh_endpoint(notified);
        }
    }

    watch watches_[limit]{};
};
}
