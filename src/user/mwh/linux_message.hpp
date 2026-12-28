// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#pragma once
#include "linux_descriptors.hpp"

namespace xos::mwh {

// One message per Linux thread. Only metadata and sender references survive
// a blocked call. Payload bytes are copied when the stream can make progress.
class linux_message {
    static constexpr u32 iov_limit = 8, copy_limit = 4096;
    static constexpr u32 peek = 2, control_truncated = 8, truncated = 0x20, dontwait = 0x40;
    static constexpr u32 nosignal = 0x4000, cloexec = 0x40000000;
    struct message_header {
        u64 name;
        i32 name_length;
        u32 padding;
        u64 vectors, count, control, control_length;
        u32 flags, tail;
    };
    struct vector { u64 address, length; };
    struct control_header { u64 length; i32 level, type; };
    struct control_record { control_header header; i32 fds[linux_rights::limit]; };
    static_assert(sizeof(message_header) == 56 && __builtin_offsetof(message_header, vectors) == 16 &&
                  __builtin_offsetof(message_header, control_length) == 40 &&
                  __builtin_offsetof(message_header, flags) == 48);
    static_assert(sizeof(vector) == 16 && sizeof(control_header) == 16 && sizeof(control_record) == 48);

    message_header header_{};
    vector vectors_[iov_limit]{};
    linux_rights held_{};
    u64 address_ = 0, length_ = 0;
    u32 flags_ = 0;
    bool write_ = false;

    static u64 aligned(u64 bytes) { return (bytes + 7) & ~u64{7}; }
    static bool span(u64 address, u64 length) {
        constexpr u64 end = u64{1} << 47;
        return !length || (address && address < end && length <= end - address);
    }
    static bool exact(socket_copy copy, u64 address, void* data, u64 length, bool write) {
        return !length || (span(address, length) && copy(address, data, length, write) == static_cast<i64>(length));
    }

    // Adjacent SOL_SOCKET / SCM_RIGHTS records form a single batch. Validate
    // the whole list before acquiring references to any of its descriptions.
    i64 capture(linux_descriptors& table, socket_copy copy) {
        u64 bytes = header_.control_length;
        if (!bytes) return 0;
        if (bytes > copy_limit) return -90;
        if (!span(header_.control, bytes)) return -14;
        i32 fds[linux_rights::limit]{};
        u32 count = 0;
        u64 address = header_.control;
        while (bytes) {
            control_header control{};
            if (bytes < sizeof(control)) return -22;
            if (!exact(copy, address, &control, sizeof(control), false)) return -14;
            if (control.length < sizeof(control) || control.length > bytes) return -22;
            if (control.level != 1 || control.type != 1) return -95;
            const u64 payload = control.length - sizeof(control);
            if (!payload || payload % sizeof(i32)) return -22;
            if (payload / sizeof(i32) > linux_rights::limit - count) return -90;
            if (!exact(copy, address + sizeof(control), fds + count, payload, false)) return -14;
            count += static_cast<u32>(payload / sizeof(i32));
            const u64 next = aligned(control.length);
            if (next >= bytes) break;
            address += next;
            bytes -= next;
        }
        return table.hold_rights(fds, count, held_);
    }

    // The broker serializes transfers. The staging buffer never spans a
    // callback into another broker operation and contains no parked state.
    inline static u8 staging_[2048]{};
    static i64 local_copy(u64 address, void* buffer, u64 length, bool write) {
        auto* stage = reinterpret_cast<u8*>(address);
        auto* ring = static_cast<u8*>(buffer);
        for (u64 i = 0; i < length; ++i) {
            if (write) stage[i] = ring[i];
            else ring[i] = stage[i];
        }
        return static_cast<i64>(length);
    }
    bool payload(u64 amount, socket_copy copy) const {
        u64 offset = 0;
        for (u32 i = 0; i < header_.count && offset < amount; ++i) {
            const auto& part = vectors_[i];
            const u64 bytes = part.length < amount - offset ? part.length : amount - offset;
            if (!exact(copy, part.address, staging_ + offset, bytes, !write_)) return false;
            offset += bytes;
        }
        return offset == amount;
    }

    i64 receive(linux_descriptors& table, linux_description& socket, u64 capacity, socket_copy copy) {
        if ((flags_ & truncated) && !socket.is_seqpacket()) return -95;
        const linux_rights* rights = nullptr;
        const i64 result = socket.socket_peek(capacity, rights);
        if (result < 0) return result;
        const auto amount = static_cast<u32>(result);
        // A present zero-length record can carry rights. A zero-capacity
        // receive can also discard a whole nonempty record without a copy.
        const bool packet = socket.is_seqpacket() && socket.socket_has_packet();
        const u32 full = packet ? socket.socket_packet_size() : amount;
        u32 flags = flags_ & cloexec;
        if (amount < full) flags |= truncated;
        u64 used = 0;
        control_record control{};
        if (rights) {
            const u64 length = sizeof(control.header) + rights->count * sizeof(i32);
            if (!header_.control || header_.control_length < length) {
                // This bounded profile never installs a prefix of a batch.
                flags |= control_truncated;
            } else {
                const auto planned = table.plan_rights(*rights, rights->count, control.fds);
                if (planned) return planned;
                control.header = {length, 1, 1};
                used = aligned(length) < header_.control_length ? aligned(length) : header_.control_length;
            }
        }
        // Peek until every target copy succeeds. An EFAULT or EMFILE leaves
        // the stream and its references intact for a fresh receive.
        if (amount && (socket.socket_read(reinterpret_cast<u64>(staging_), amount, peek, local_copy) != result ||
                       !payload(amount, copy))) return -14;
        i32 name_length = 0;
        if (used && !exact(copy, header_.control, &control, control.header.length, true)) return -14;
        if (header_.name && !exact(copy, address_ + __builtin_offsetof(message_header, name_length),
                                   &name_length, sizeof(name_length), true)) return -14;
        if (!exact(copy, address_ + __builtin_offsetof(message_header, control_length), &used, sizeof(used), true) ||
            !exact(copy, address_ + __builtin_offsetof(message_header, flags), &flags, sizeof(flags), true))
            return -14;
        if (used) {
            const auto installed = table.install_rights(*rights, rights->count, control.fds, (flags & cloexec) != 0);
            if (installed) return installed;
        }
        if ((amount || packet) && !(flags_ & peek)) {
            const auto consumed = socket.socket_consume(amount);
            if (consumed) return consumed;
        }
        return (flags_ & truncated) ? static_cast<i64>(full) : result;
    }

public:
    linux_message() = default;
    linux_message(const linux_message&) = delete;
    linux_message& operator=(const linux_message&) = delete;

    u64 length() const { return length_; }
    bool has_rights() const { return held_.count != 0; }

    void clear(linux_descriptors& table) {
        if (held_.count) (void)table.drop_rights(held_);
        address_ = length_ = 0;
    }
    i64 load(linux_descriptors& table, u64 address, bool write, u32 flags, socket_copy copy) {
        clear(table);
        if (flags & ~(dontwait | (write ? nosignal : (peek | truncated | cloexec)))) return -95;
        if (!copy || !exact(copy, address, &header_, sizeof(header_), false)) return -14;
        if (write && header_.name && header_.name_length) return -95;
        if (header_.count > iov_limit) return -90;
        if (!exact(copy, header_.vectors, vectors_, header_.count * sizeof(vector), false)) return -14;
        for (u32 i = 0; i < header_.count; ++i) {
            const auto& part = vectors_[i];
            if (part.length > copy_limit - length_) return -90;
            if (!span(part.address, part.length)) return -14;
            length_ += part.length;
        }
        if (write) {
            const auto error = capture(table, copy);
            if (error) return error;
        }
        address_ = address;
        flags_ = flags;
        write_ = write;
        return 0;
    }
    i64 transfer(linux_descriptors& table, linux_description& socket, socket_copy copy) {
        if (!address_ || !copy) return -22;
        if (!socket.is_socket()) return -88;
        if (!write_) return receive(table, socket, length_, copy);
        // Reject binding-local attachments before waiting for queue space
        // or fetching payload pages from the target.
        const auto error = socket.check_rights(held_);
        if (error) return error;
        // Admission uses the entire record size. The socket chooses short
        // writes for streams and reserves complete records for SEQPACKET.
        const auto amount = socket.socket_writable(length_, has_rights());
        if (amount < 0) return amount;
        if (static_cast<u64>(amount) > sizeof(staging_)) return -90;
        if (!payload(static_cast<u64>(amount), copy)) return -14;
        return socket.socket_write(reinterpret_cast<u64>(staging_), static_cast<u64>(amount), flags_, local_copy, held_);
    }
};
}
