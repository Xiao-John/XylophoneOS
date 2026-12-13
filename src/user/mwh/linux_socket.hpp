// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <xos/abi_types.hpp>

namespace xos::mwh {

using socket_copy = i64 (*)(u64, void*, u64, bool);
class linux_descriptors;
struct linux_description;

// Ownership passes from a pending send to one stream batch. A peek borrows
// the batch only for the current serialized broker operation.
struct linux_rights {
    static constexpr u32 limit = 8;
    u32 count = 0;
    linux_description* entries[limit]{};
    linux_rights() = default;
    linux_rights(const linux_rights&) = delete;
    linux_rights& operator=(const linux_rights&) = delete;
    void discard();

private:
    friend class linux_descriptors;
    friend class linux_socket_pair;
    friend struct linux_description;
    linux_descriptors* owner = nullptr;

    void take(linux_rights& held) {
        count = held.count;
        owner = held.owner;
        for (u32 i = 0; i < count; ++i) {
            entries[i] = held.entries[i];
            held.entries[i] = nullptr;
        }
        held.count = 0;
        held.owner = nullptr;
    }
};

// Each stream belongs to its reader. SHUT_RD and the other endpoint's
// SHUT_WR close the same direction, leaving already queued bytes readable.
class linux_socket_pair {
    friend struct linux_description;
    friend class linux_descriptors;
    static constexpr u32 capacity = 2048;
    static constexpr u32 batch_limit = 4;
    static constexpr u32 peek = 0x2, dontwait = 0x40, nosignal = 0x4000;
    struct stream {
        u8 bytes[capacity];
        u32 head, used;
        bool closed;
        struct batch {
            // Half-open offsets relative to the next unread byte, independent
            // of the physical wrap point of the data ring.
            u32 begin, end;
            linux_rights rights;
        };
        batch batches[batch_limit]{};
        u32 front = 0, pending = 0;

        i64 writable(u64 count, bool attached) const {
            if (!count) return attached ? -22 : 0;
            if (closed) return -32;
            if (attached && pending == batch_limit) return -105;
            if (used == capacity) return -11;
            const u32 available = capacity - used;
            return count < available ? static_cast<i64>(count) : available;
        }
        i64 preview(u64 count, const linux_rights*& attached) const {
            attached = nullptr;
            if (!count) return 0;
            if (!used) return closed ? 0 : -11;
            const u32 end = pending ? batches[front].end : used;
            const u32 amount = count < end ? static_cast<u32>(count) : end;
            if (pending && amount > batches[front].begin)
                attached = &batches[front].rights;
            return amount;
        }
        void discard_front() {
            batches[front].rights.discard();
            front = (front + 1) % batch_limit;
            --pending;
        }
        i64 consume(u32 amount) {
            if (amount > used || (pending && amount > batches[front].end))
                return -22;
            // Consuming even one byte of an attached send consumes its
            // ancillary data. Unread payload remains ordinary stream data.
            if (pending && amount > batches[front].begin)
                discard_front();
            for (u32 i = 0; i < pending; ++i) {
                auto& item = batches[(front + i) % batch_limit];
                item.begin -= amount;
                item.end -= amount;
            }
            head = (head + amount) % capacity;
            used -= amount;
            return 0;
        }

        i64 transfer(u64 address, u64 count, u32 flags, socket_copy copy, bool to_user,
                     linux_rights* held = nullptr) {
            if (flags & ~(dontwait | (to_user ? peek : nosignal)))
                return -95;
            const linux_rights* attached = nullptr;
            const auto available = to_user ? preview(count, attached) : writable(count, held && held->count);
            if (available <= 0)
                return available;
            const u32 amount = static_cast<u32>(available);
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
                if (held && held->count) {
                    auto& item = batches[(front + pending) % batch_limit];
                    item.begin = used;
                    item.end = used + amount;
                    item.rights.take(*held);
                    ++pending;
                }
                used += amount;
            } else if (!(flags & peek)) {
                (void)consume(amount);
            }
            return amount;
        }
    };

    stream incoming_[2]{};
    u32 endpoints_ = 0;
    linux_descriptors* table_ = nullptr;

    void open(linux_descriptors* table) {
        // Reset metadata only. No byte is exposed until a write commits.
        for (auto& direction : incoming_) {
            direction.head = direction.used = 0;
            direction.front = direction.pending = 0;
            direction.closed = false;
        }
        table_ = table;
        endpoints_ = 2;
    }
    void release(u32 side) {
        // A description retains one endpoint across dup and blocked I/O.
        // Only this reader is gone. Its peer may still drain data and rights.
        auto& rx = incoming_[side];
        while (rx.pending) rx.discard_front();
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
