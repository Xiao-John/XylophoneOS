// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include "virtio_socket.hpp"
#include "virtio_socket_wire.hpp"
#include "virtio_stream.hpp"

namespace xos::virtio_socket {
namespace {
using namespace virtio_stream;
port<0x10531af4, packet_bytes> transport;
flow stream;
u32 offset, remaining;

// Briefly yield for an in-flight descriptor. After this budget runs out,
// reuse the normal tick sleep until completion or the original deadline.
constexpr u32 retry_limit = 8;
bool wait_packet(u32& retries) {
    if (!retries) return rest();
    --retries;
    sdk::yield();
    return true;
}

u64 guest_cid() {
    auto* config = reinterpret_cast<volatile u32*>(transport.config.address);
    for (u32 count = 0; count < 8; ++count) {
        const u8 before = transport.field<u8>(21);
        const u32 low = config[0], high = config[1];
        if (before == transport.field<u8>(21))
            return !high && low > host_cid && low != ~u32{0} ? low : 0;
    }
    return 0;
}
bool healthy() {
    if (!transport.ready()) return false;
    u32 bytes = 0;
    const auto event = transport.event.poll(bytes);
    if (!event) return true;
    // There is no listening socket or reconnect across VM generations.
    if (event > 0 && bytes == 4) stream.cid = guest_cid();
    stream.established = false;
    return false;
}
bool send(operation op, const void* data = nullptr, u32 count = 0) {
    // A timed-out TX descriptor is still owned by the device until reset.
    if (transport.tx.pending || count > capacity || (count && (!data || count > stream.available())) ||
        !healthy()) return false;
    const header packet{stream.cid, host_cid, local_port, stream.port, count, 1, op,
                        op == operation::shutdown ? 3u : 0u, capacity, stream.consumed};
    auto* target = transport.tx.memory->data;
    __builtin_memcpy(target, &packet, sizeof(packet));
    if (count) __builtin_memcpy(target + sizeof(packet), data, count);
    if (!transport.post(transport.tx, sizeof(packet) + count)) return false;
    const u64 start = now();
    u32 retries = retry_limit;
    u32 ignored;
    for (;;) {
        const i64 result = transport.tx.poll(ignored);
        if (result > 0) { stream.sent += count; return true; }
        if (result < 0 || now() - start > timeout_ns * 5 || !wait_packet(retries) || !healthy()) return false;
    }
}
bool next_packet(u64 deadline) {
    if (remaining) return false;
    u32 retries = deadline == ~u64{0} ? 0 : retry_limit;
    u32 size = 0;
    while (healthy() && now() < deadline) {
        const i64 result = transport.rx.poll(size);
        if (result < 0) return false;
        if (!result) {
            if (!wait_packet(retries)) return false;
            continue;
        }
        header packet{};
        if (size >= sizeof(packet)) __builtin_memcpy(&packet, transport.rx.memory->data, sizeof(packet));
        if (!stream.accept(packet, size)) {
            if (packet.op != operation::reset) (void)send(operation::reset);
            stream.established = false;
            return false;
        }
        if (packet.op == operation::reset || packet.op == operation::shutdown) {
            if (packet.op == operation::shutdown) (void)send(operation::reset);
            stream.established = false;
            return false;
        }
        if (packet.length) {
            offset = sizeof(packet);
            remaining = packet.length;
            return true;
        }
        if (!transport.post(transport.rx, packet_bytes)) return false;
        if (packet.op == operation::credit_request && !send(operation::credit)) return false;
        return true;
    }
    return false;
}
}

bool connect(u32 host_port) {
    if (!host_port || !transport.initialize()) return false;
    stream = {};
    stream.cid = guest_cid();
    stream.port = host_port;
    return stream.cid && send(operation::request) && next_packet(now() + 5 * timeout_ns) && stream.established;
}
bool read(void* bytes, u32 count, bool wait_for_first) {
    auto* destination = static_cast<u8*>(bytes);
    // Idle sessions can outlive a pause. Once a frame starts, its header
    // and payload each have a finite assembly deadline.
    u64 deadline = wait_for_first ? ~u64{0} : now() + 30 * timeout_ns;
    while (count) {
        if (!remaining) {
            if (!next_packet(deadline)) return false;
            continue;
        }
        if (wait_for_first) {
            deadline = now() + 30 * timeout_ns;
            wait_for_first = false;
        }
        const u32 part = count < remaining ? count : remaining;
        __builtin_memcpy(destination, transport.rx.memory->data + offset, part);
        destination += part;
        offset += part;
        remaining -= part;
        count -= part;
        stream.consumed += part;
        if (!remaining && (!transport.post(transport.rx, packet_bytes) ||
                           (count && !send(operation::credit)))) return false;
    }
    return true;
}
bool write(const void* bytes, u32 count) {
    const auto* source = static_cast<const u8*>(bytes);
    const u64 deadline = now() + 10 * timeout_ns;
    while (count) {
        if (!stream.established || now() >= deadline) return false;
        if (!stream.available()) {
            if (!send(operation::credit_request) || !next_packet(deadline) || remaining) return false;
            continue;
        }
        u32 part = count < stream.available() ? count : stream.available();
        if (part > 4096) part = 4096;
        if (!send(operation::data, source, part)) return false;
        source += part;
        count -= part;
    }
    return true;
}
void close() {
    if (stream.established && send(operation::shutdown)) {
        const u64 deadline = now() + timeout_ns;
        while (stream.established && !remaining && next_packet(deadline)) {}
        if (stream.established) (void)send(operation::reset);
    }
    transport.close();
    stream = {};
    offset = remaining = 0;
}
}
