// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#pragma once
#include "linux_identity.hpp"
#include <xos/abi_types.hpp>

namespace xos::mwh {

using socket_copy = i64 (*)(u64, void*, u64, bool);
class linux_descriptors;
class linux_display;
class linux_socket_pair;
struct linux_description;

// Owned by the broker, shared by its unconnected display sockets. Only the
// connected endpoint may release the native display session.
struct linux_display_link {
    linux_socket_pair* active = nullptr;
    void (*close)() = nullptr;
};

// Ownership passes from a pending send to one queued batch. A peek borrows
// the batch only for the current serialized broker operation.
struct linux_rights {
    static constexpr u32 limit = 8;
    u32 count = 0;
    linux_description* entries[limit]{};
    linux_rights() = default;
    linux_rights(const linux_rights&) = delete;
    linux_rights& operator=(const linux_rights&) = delete;
    bool has_memory() const;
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

// Each direction belongs to its reader. SHUT_RD and the other endpoint's
// SHUT_WR close the same direction, leaving already queued bytes readable.
class linux_socket_pair {
    friend class linux_display;
    friend struct linux_description;
    friend class linux_descriptors;
    static constexpr u32 capacity = 2048;
    static constexpr u32 batch_limit = 4, packet_limit = 16;
    static constexpr u32 peek = 0x2, trunc = 0x20, dontwait = 0x40, nosignal = 0x4000;
    struct stream {
        u8 bytes[capacity];
        u32 head, used;
        bool closed, sequenced;
        // Packets use a separate FIFO so zero-byte records can carry rights.
        // Only attached records advance the shared rights queue.
        struct packet { u16 size; bool attached; };
        packet packets[packet_limit]{};
        u32 first_packet = 0, packet_count = 0;
        struct batch {
            // STREAM only. Half-open offsets relative to the next unread byte.
            u32 begin, end;
            linux_rights rights;
        };
        batch batches[batch_limit]{};
        u32 front = 0, pending = 0;

        i64 writable(u64 count, bool attached) const {
            if (!sequenced && !count) return attached ? -22 : 0;
            if (closed) return -32;
            if (sequenced && count > capacity) return -90;
            if (attached && pending == batch_limit) return -105;
            const u32 available = capacity - used;
            if (sequenced) {
                if (packet_count == packet_limit || count > available) return -11;
                return static_cast<i64>(count);
            }
            if (!available) return -11;
            return count < available ? static_cast<i64>(count) : available;
        }
        i64 preview(u64 count, const linux_rights*& attached) const {
            attached = nullptr;
            if (sequenced) {
                if (!packet_count) return closed ? 0 : -11;
                const auto& record = packets[first_packet];
                if (record.attached) attached = &batches[front].rights;
                return count < record.size ? static_cast<i64>(count) : record.size;
            }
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
            if (sequenced) {
                const auto& record = packets[first_packet];
                if (!packet_count || amount > record.size) return -22;
                if (record.attached) discard_front();
                amount = record.size; // Short receives discard the tail.
                first_packet = (first_packet + 1) % packet_limit;
                --packet_count;
            } else {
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
            }
            head = (head + amount) % capacity;
            used -= amount;
            return 0;
        }

        i64 transfer(u64 address, u64 count, u32 flags, socket_copy copy, bool to_user,
                     linux_rights* held = nullptr) {
            const u64 limit = copy && address ? ~u64{0} - address : 0;
            return transfer_parts(count, flags, [address, copy](u64 offset, void* data, u64 size, bool out) {
                return copy(address + offset, data, size, out);
            }, to_user, held, limit);
        }
        template<class Copy>
        i64 transfer_parts(u64 count, u32 flags, Copy copy, bool to_user,
                           linux_rights* held = nullptr, u64 limit = ~u64{0}) {
            const u32 read_flags = peek | (sequenced ? trunc : 0);
            if (flags & ~(dontwait | (to_user ? read_flags : nosignal)))
                return -95;
            const linux_rights* attached = nullptr;
            const bool with_rights = held && held->count;
            const auto available = to_user ? preview(count, attached) : writable(count, with_rights);
            if (available < 0 || (!available && (!sequenced || (to_user && !packet_count))))
                return available;
            const u32 amount = static_cast<u32>(available);
            if (amount > limit) return -14;
            const u32 result = (flags & trunc) ? packets[first_packet].size : amount;
            const u32 start = to_user ? head : (head + used) % capacity;
            const u32 first = amount < capacity - start ? amount : capacity - start;
            const u32 second = amount - first;
            if ((first && copy(0, bytes + start, first, to_user) != first) ||
                (second && copy(first, bytes, second, to_user) != second))
                return -14;
            // Writes only touched free storage. Commit either direction once
            // both segments succeeded, preserving the queue on a copy fault.
            if (!to_user) {
                if (with_rights) {
                    auto& item = batches[(front + pending) % batch_limit];
                    item.begin = used;
                    item.end = used + amount;
                    item.rights.take(*held);
                    ++pending;
                }
                if (sequenced) {
                    packets[(first_packet + packet_count) % packet_limit] = {static_cast<u16>(amount), with_rights};
                    ++packet_count;
                }
                used += amount;
            } else if (!(flags & peek)) {
                (void)consume(amount);
            }
            return result;
        }
    };

    stream incoming_[2]{};
    u32 endpoints_ = 0;
    // Both endpoints of a socketpair have the identity of its creator.
    // A virtual display socket has no Linux peer.
    linux_credentials creator_{};
    linux_descriptors* table_ = nullptr;
    linux_display_link* display_ = nullptr;
    bool connected_ = false;
    bool abstract_peer_ = false;
    void disconnect() {
        if (display_ && display_->active == this) {
            display_->active = nullptr;
            display_->close();
        }
        incoming_[0].closed = incoming_[1].closed = true;
    }

    bool inheritable() const {
        if (!creator_.pid || display_) return false;
        // A queued memfd still belongs to its original execution binding,
        // even when the sender has closed every visible descriptor for it.
        for (const auto& direction : incoming_)
            for (const auto& batch : direction.batches)
                if (batch.rights.has_memory()) return false;
        return true;
    }
    void open(linux_descriptors* table, bool sequenced, linux_credentials creator = {}) {
        // Reset metadata only. No byte is exposed until a write commits.
        for (auto& direction : incoming_) {
            direction.head = direction.used = 0;
            direction.front = direction.pending = 0;
            direction.first_packet = direction.packet_count = 0;
            direction.sequenced = sequenced;
            direction.closed = false;
        }
        table_ = table;
        creator_ = creator;
        display_ = nullptr;
        abstract_peer_ = false;
        connected_ = true;
        endpoints_ = 2;
    }
    void release(u32 side) {
        // A description retains one endpoint across dup and blocked I/O.
        // Only this reader is gone. Its peer may still drain data and rights.
        auto& rx = incoming_[side];
        while (rx.pending) rx.discard_front();
        disconnect();
        --endpoints_;
    }
    i64 shutdown(u32 side, u32 how) {
        if (!connected_) return -107;
        if (how > 2)
            return -22;
        if (how != 1)
            incoming_[side].closed = true;
        if (how != 0)
            incoming_[side ^ 1].closed = true;
        return 0;
    }
    u32 ready(u32 side) const {
        if (!connected_) return 0x314; // unconnected stream: HUP | OUT | WRNORM | WRBAND
        const auto& rx = incoming_[side];
        const auto& tx = incoming_[side ^ 1];
        u32 mask = 0;
        if (rx.used || rx.packet_count || rx.closed)
            mask |= 0x041; // IN | RDNORM
        if (rx.closed)
            mask |= 0x2000; // RDHUP
        if ((tx.used < capacity && tx.packet_count < packet_limit) || tx.closed)
            mask |= 0x304; // OUT | WRNORM | WRBAND, including immediate EPIPE
        if (rx.closed && tx.closed)
            mask |= 0x010; // HUP
        return mask;
    }
};
}
