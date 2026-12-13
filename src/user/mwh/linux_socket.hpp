// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <xos/abi_types.hpp>

namespace xos::mwh {

using socket_copy = i64 (*)(u64, void*, u64, bool);

// Each stream belongs to its reader. SHUT_RD and the other endpoint's
// SHUT_WR close the same direction, leaving already queued bytes readable.
class linux_socket_pair {
    friend struct linux_description;
    friend class linux_descriptors;
    static constexpr u32 capacity = 2048;
    static constexpr u32 peek = 0x2, dontwait = 0x40, nosignal = 0x4000;
    struct stream {
        u8 bytes[capacity];
        u32 head, used;
        bool closed;

        i64 transfer(u64 address, u64 count, u32 flags, socket_copy copy, bool to_user) {
            if (flags & ~(dontwait | (to_user ? peek : nosignal)))
                return -95;
            if (!count)
                return 0;
            if (!to_user && closed)
                return -32;
            const u32 available = to_user ? used : capacity - used;
            if (!available)
                return closed ? 0 : -11;
            const u32 amount = count < available ? static_cast<u32>(count) : available;
            if (!copy || !address || address > ~u64{0} - amount)
                return -14;
            const u32 start = to_user ? head : (head + used) % capacity;
            const u32 first = amount < capacity - start ? amount : capacity - start;
            const u32 second = amount - first;
            if (copy(address, bytes + start, first, to_user) != first ||
                (second && copy(address + first, bytes, second, to_user) != second))
                return -14;
            // Writes only touched free storage. Commit either direction once
            // both segments succeeded, preserving the queue on a copy fault.
            if (!to_user) {
                used += amount;
            } else if (!(flags & peek)) {
                head = (head + amount) % capacity;
                used -= amount;
            }
            return amount;
        }
    };

    stream incoming_[2]{};
    u32 endpoints_ = 0;

    void open() {
        // Reset metadata only. No byte is exposed until a write commits.
        for (auto& direction : incoming_) {
            direction.head = direction.used = 0;
            direction.closed = false;
        }
        endpoints_ = 2;
    }
    void release() {
        // A description retains one endpoint across dup and blocked I/O.
        incoming_[0].closed = incoming_[1].closed = true;
        --endpoints_;
    }
    i64 shutdown(u32 side, u32 how) {
        if (how > 2)
            return -22;
        if (how != 1)
            incoming_[side].closed = true;
        if (how != 0)
            incoming_[side ^ 1].closed = true;
        return 0;
    }
    u32 ready(u32 side) const {
        const auto& rx = incoming_[side];
        const auto& tx = incoming_[side ^ 1];
        u32 mask = 0;
        if (rx.used || rx.closed)
            mask |= 0x041; // IN | RDNORM
        if (rx.closed)
            mask |= 0x2000; // RDHUP
        if (tx.used < capacity || tx.closed)
            mask |= 0x304; // OUT | WRNORM | WRBAND, including immediate EPIPE
        if (rx.closed && tx.closed)
            mask |= 0x010; // HUP
        return mask;
    }
};
}
