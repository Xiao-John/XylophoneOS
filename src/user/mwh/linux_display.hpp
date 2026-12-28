// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#pragma once
#include "linux_descriptors.hpp"
#include "x11_bridge.hpp"

namespace xos::mwh {

// A per-broker AF_UNIX stream endpoint. No pathname is passed to Files,
// Interactium, or a host socket. Both spellings name the same private display.
class linux_display {
    linux_display_link link_{nullptr, x11_bridge::close};

    static constexpr char name[] = "/tmp/.X11-unix/X0";
    struct unix_address { u16 family; u8 path[108]; };
    static_assert(sizeof(unix_address) == 110);

    static i64 check_address(u64 address, u32 length, socket_copy copy, bool& abstract) {
        unix_address value{};
        if (length <= sizeof(value.family) || length > sizeof(value)) return -22;
        if (!copy || !address || address > ~u64{0} - length ||
            copy(address, &value, length, false) != length) return -14;
        if (value.family != 1) return -97;
        const u32 bytes = length - static_cast<u32>(sizeof(value.family));
        const u32 prefix = value.path[0] ? 0 : 1;
        const u32 end = prefix + sizeof(name) - 1;
        // Abstract names include every supplied byte, even a trailing NUL.
        if (bytes < end || (prefix && bytes != end)) return -111;
        for (u32 i = 0; i < sizeof(name) - 1; ++i)
            if (value.path[prefix + i] != static_cast<u8>(name[i])) return -111;
        if (bytes > end && value.path[end]) return -111;
        abstract = prefix != 0;
        return 0;
    }

public:
    linux_display() = default;
    linux_display(const linux_display&) = delete;
    linux_display& operator=(const linux_display&) = delete;
    bool active() const { return link_.active != nullptr; }

    i64 socket(linux_descriptors& table, u32 family, u32 type, u32 protocol) {
        if (family != 1) return -97;
        if (type & ~(0xfu | table.nonblock | table.open_cloexec)) return -22;
        if ((type & 0xf) != 1) return -94;
        if (protocol) return -93;
        const u32 flags = type & (table.nonblock | table.open_cloexec);
        u32 index = 0;
        const i64 fd = table.destination(flags, false, index);
        if (fd < 0) return fd;
        for (auto& pair : table.sockets_) {
            if (pair.endpoints_) continue;
            pair.open(&table, false);
            pair.endpoints_ = 1;
            pair.display_ = &link_;
            pair.connected_ = false;
            linux_description description{};
            description.socket = &pair;
            description.flags = 2 | (flags & table.nonblock);
            description.references = 1;
            table.commit(static_cast<u32>(fd), index, description, flags);
            return fd;
        }
        return -23;
    }

    i64 connect(linux_descriptors& table, u32 fd, u64 address, u32 length, socket_copy copy) {
        auto* description = table.get(fd);
        if (!description) return -9;
        auto* pair = description->socket;
        if (!pair) return -88;
        if (pair->display_ != &link_ || pair->connected_) return -106;
        bool abstract = false;
        const auto error = check_address(address, length, copy, abstract);
        if (error) return error;
        if (active()) return -111;
        const auto opened = x11_bridge::open();
        if (opened) return opened;
        pair->abstract_peer_ = abstract;
        pair->connected_ = true;
        link_.active = pair;
        return 0;
    }

    // Linux copies a prefix bounded by the caller's signed length, then
    // reports the full sockaddr length even when the prefix was empty.
    // A socketpair and an unbound local endpoint have just sa_family_t.
    static i64 socket_name(linux_descriptors& table, u32 fd, u64 address, u64 length,
                           bool peer, socket_copy copy) {
        auto* description = table.get(fd);
        if (!description) return -9;
        const auto* pair = description->socket;
        if (!pair) return -88;
        if (peer && !pair->connected_) return -107;
        unix_address value{1, {}};
        u32 full = sizeof(value.family);
        if (peer && pair->display_) {
            const u32 prefix = pair->abstract_peer_ ? 1 : 0;
            for (u32 i = 0; i < sizeof(name) - 1; ++i)
                value.path[prefix + i] = static_cast<u8>(name[i]);
            // The abstract leading zero replaces the pathname's final NUL.
            full += sizeof(name);
        }
        u32 capacity = 0;
        if (!copy || !length || length > ~u64{0} - sizeof(capacity) ||
            copy(length, &capacity, sizeof(capacity), false) != sizeof(capacity)) return -14;
        if (capacity > 0x7fffffff) return -22;
        const u32 count = capacity < full ? capacity : full;
        if (count && (!address || address > ~u64{0} - count ||
                      copy(address, &value, count, true) != count)) return -14;
        return copy(length, &full, sizeof(full), true) == sizeof(full) ? 0 : -14;
    }

    // One contiguous segment per direction per broker turn bounds display
    // work even when both the client and the server produce an endless stream.
    template<class Notify>
    bool service(u64 binding, Notify notify) {
        auto* pair = link_.active;
        if (!pair) return true;
        auto& tx = pair->incoming_[1];
        auto& rx = pair->incoming_[0];
        constexpr u32 capacity = linux_socket_pair::capacity;
        bool input = false, output = false;
        if (tx.used) {
            const u32 amount = tx.used < capacity - tx.head ? tx.used : capacity - tx.head;
            const i64 sent = x11_bridge::send(tx.bytes + tx.head, amount);
            if (sent > 0 && sent <= amount) {
                (void)tx.consume(static_cast<u32>(sent));
                output = true;
            } else if (sent != -11) {
                pair->disconnect();
            }
        }
        if (!rx.closed && rx.used < capacity) {
            const u32 start = (rx.head + rx.used) % capacity;
            const u32 room = capacity - rx.used;
            const u32 amount = room < capacity - start ? room : capacity - start;
            const i64 received = x11_bridge::receive(rx.bytes + start, amount);
            if (received > 0 && received <= amount) {
                rx.used += static_cast<u32>(received);
                input = true;
            } else if (received != -11) {
                pair->disconnect();
            }
        }
        if (rx.closed && tx.closed && !tx.used) pair->disconnect();
        if (active() && !input && !output) return true;
        // The virtual peer has no Linux fd. Its side identifies the same
        // stream for edge-triggered notifications on every alias.
        linux_description peer{};
        peer.socket = pair;
        peer.socket_side = 1;
        return notify(binding, peer, input, output);
    }
};
} // namespace xos::mwh
