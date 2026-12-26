// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#pragma once
#include "linux_descriptors.hpp"
#include "linux_threads.hpp"
#include "linux_epoll.hpp"

namespace xos::mwh {

// Each waiting thread snapshots the Linux pollfd array in broker storage.
// The parallel generations identify descriptor slots without retaining objects.
class linux_poll_wait {
    struct poll_entry {
        i32 fd;
        u16 events, revents;
    };
    static_assert(sizeof(poll_entry) == 8 && __builtin_offsetof(poll_entry, revents) == 6);
    static_assert(sizeof(poll_entry) + sizeof(u64) <= 16);

    static constexpr u16 input = 0x001, output = 0x004, error = 0x008, hangup = 0x010, invalid = 0x020;
    static constexpr u16 read_normal = 0x040, write_normal = 0x100;
    poll_entry entries_[linux_descriptors::limit]{};
    u64 generations_[linux_descriptors::limit]{};
    u64 address_ = 0;
    u32 count_ = 0;

    u16 revents(const linux_descriptors& table, const linux_epoll& queues, u32 index) const {
        const auto& entry = entries_[index];
        if (entry.fd < 0)
            return 0;
        const u32 fd = static_cast<u32>(entry.fd);
        const auto* description = table.get(fd);
        if (!description || generations_[index] != table.generation(fd))
            return invalid;
        u16 available = 0;
        if (description->is_eventfd()) {
            if (description->readable())
                available |= input;
            if (description->writable())
                available |= output;
        } else if (description->is_socket()) {
            available = static_cast<u16>(description->socket_ready());
        } else if (description->is_pipe()) {
            available = static_cast<u16>(description->pipe_ready());
        } else if (description->is_epoll()) {
            if (queues.ready(*description))
                available = input | read_normal;
        } else if (description->console) {
            // Native stdin belongs to the launcher. This profile reports
            // POLLERR for it and its aliases, regardless of requested events.
            if (!description->handle)
                return error;
            available = output | write_normal;
        } else {
            // Linux regular files report the default mask even on a read-only
            // open. The write operation still checks the access mode.
            available = input | output | read_normal | write_normal;
        }
        return static_cast<u16>((entry.events | error | hangup) & available);
    }

public:
    void clear() {
        count_ = 0;
        address_ = 0;
    }
    i64 load(const linux_descriptors& table, u64 address, u32 count, target_copy copy) {
        clear();
        if (count > linux_descriptors::limit)
            return -22;
        if (!count)
            return 0;
        const u64 bytes = sizeof(poll_entry) * count;
        if (!copy || !address || address > ~u64{0} - bytes ||
            copy(address, entries_, bytes, false) != static_cast<i64>(bytes))
            return -14;
        for (u32 i = 0; i < count; ++i)
            generations_[i] = table.generation(static_cast<u32>(entries_[i].fd));
        address_ = address;
        count_ = count;
        return 0;
    }
    bool ready(const linux_descriptors& table, const linux_epoll& queues) const {
        for (u32 i = 0; i < count_; ++i)
            if (revents(table, queues, i))
                return true;
        return false;
    }
    i64 publish(const linux_descriptors& table, const linux_epoll& queues, target_copy copy) const {
        i64 ready_count = 0;
        for (u32 i = 0; i < count_; ++i) {
            u16 value = revents(table, queues, i);
            const u64 destination = address_ + sizeof(poll_entry) * i + __builtin_offsetof(poll_entry, revents);
            if (!copy || copy(destination, &value, sizeof(value), true) != static_cast<i64>(sizeof(value)))
                return -14;
            if (value)
                ++ready_count;
        }
        return ready_count;
    }
};
}
