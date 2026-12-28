// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#pragma once
#include <xos/abi_types.hpp>

namespace xos::virtio_socket {
enum class operation : u16 { request = 1, response, reset, shutdown, data, credit, credit_request };
struct [[gnu::packed]] header {
    u64 source, destination;
    u32 source_port, destination_port, length;
    u16 type;
    operation op;
    u32 flags, allocation, forwarded;
};
static_assert(sizeof(header) == 44);
inline constexpr u32 capacity = 65536;
inline constexpr u32 packet_bytes = capacity + sizeof(header);
inline constexpr u64 host_cid = 2;
inline constexpr u32 local_port = 4051;

struct flow {
    u64 cid;
    u32 port, sent, consumed, peer_allocation, peer_forwarded;
    bool established;

    u32 available() const {
        const u32 outstanding = sent - peer_forwarded;
        return outstanding < peer_allocation ? peer_allocation - outstanding : 0;
    }
    bool accept(const header& packet, u32 bytes) {
        if (bytes < sizeof(header) || bytes > packet_bytes || packet.length != bytes - sizeof(header) ||
            packet.source != host_cid || packet.destination != cid ||
            packet.source_port != port || packet.destination_port != local_port || packet.type != 1 ||
            (packet.op != operation::data && packet.length) ||
            (packet.op == operation::shutdown ? (!packet.flags || (packet.flags & ~3u)) : packet.flags != 0) ||
            (packet.forwarded - peer_forwarded) > (sent - peer_forwarded)) return false;
        if (!established) {
            if (packet.op != operation::response) return false;
            established = true;
        } else if (packet.op != operation::credit_request && packet.op != operation::credit &&
                   packet.op != operation::data && packet.op != operation::shutdown &&
                   packet.op != operation::reset) return false;
        peer_allocation = packet.allocation;
        peer_forwarded = packet.forwarded;
        return true;
    }
};
}
