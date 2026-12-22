// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#pragma once
#include <xos/abi_types.hpp>

namespace xos::net2 {
inline constexpr char service_name[] = "net2";
inline constexpr u32 version = 2, header_bytes = 64, payload_bytes = 1024;
inline constexpr u32 client_sessions = 12, session_limit = 13, connection_limit = 24;
// Old v2 clients reject configuration snapshots with more than four tickets.
inline constexpr u32 dns_ticket_capacity = 4;
// Each inherited process-budget domain shares these service-owned ceilings.
inline constexpr u32 sessions_per_domain = 4, connections_per_domain = 8, dns_tickets_per_domain = 2;
inline constexpr u32 connections_per_session = 2, tcp_receive_bytes = 8192, udp_queue_limit = 4;
inline constexpr u64 max_request_ns = 30'000'000'000ull, idle_ns = 60'000'000'000ull;
inline constexpr u64 reply_timeout_ns = 500'000'000ull;
inline constexpr u32 permitted_address = 0x0a000202;
inline constexpr u32 static_address = 0x0a00020f, static_mask = 0xffffff00;
inline constexpr bool valid_static_resolver(u32 address) {
    const u32 network = static_address & static_mask;
    return (address & static_mask) == network && address != static_address &&
           address != network && address != (network | ~static_mask);
}
enum class protocol : u16 { none = 0, tcp = 1, udp = 2 };
enum class operation : u32 {
    information = 1, open = 2, status = 3, send = 4, receive = 5,
    close = 6, cancel = 7, revoke_peer = 8, stop = 9,
    configuration = 10, configure = 11, resolve_start = 12, resolve_result = 13, resolve_cancel = 14,
    capabilities = 15, readiness = 16, shutdown_write = 17, lease_status = 18, readiness_bind = 19, shutdown_read = 20, open_endpoint = 21, link_status = 22
};
inline constexpr i64 invalid = -201, denied = -202, resources = -203, would_block = -204;
inline constexpr i64 timeout = -205, closed = -206, io = -207, unsupported = -208;
inline constexpr i64 buffer_too_small = -209, reset = -210;
inline constexpr i64 name_not_found = -211, name_no_data = -212, dns_failure = -213;
inline constexpr i64 dns_refused = -214, dns_truncated = -215, config_changed = -216, dns_expired = -217;
inline constexpr u32 configuration_revision = 1, resolve_in_a = 1, dns_name_limit = 253;
enum class network_mode : u32 { disabled = 0, static_direct = 1, dhcp = 2 };
inline constexpr bool unicast_ipv4(u32 address) {
    const u32 first = address >> 24;
    return first && first != 127 && first < 224;
}
inline constexpr bool valid_lease_configuration(u32 address, u32 mask, u32 gateway, u32 resolver) {
    const u32 inverse = ~mask, host = address & inverse;
    return mask && inverse >= 3 && !(inverse & (inverse + 1)) && unicast_ipv4(address) &&
        host && host != inverse &&
        (!gateway || (unicast_ipv4(gateway) && (gateway & mask) == (address & mask) &&
                       (gateway & inverse) && (gateway & inverse) != inverse && gateway != address)) &&
        (!resolver || (unicast_ipv4(resolver) && resolver != address));
}
inline constexpr u32 lease_revision = 1;
struct lease_snapshot {
    u32 revision, state, reason, reserved;
    u64 epoch, request_sent, t1, t2, expires;
    u32 server, address, mask, gateway, resolver, accepted, rejected, conflicts;
    u32 start_attempts, start_failures;
};
inline constexpr u32 connecting = 1, connected = 2, eof = 4, failed = 8;
inline constexpr u32 socket_extension_revision = 1;
inline constexpr u32 capability_readiness = 1, capability_shutdown_write = 2;
inline constexpr u32 socket_extension_revision_2 = 2, capabilities_extended = 1;
inline constexpr u32 capability_readiness_page = 4, capability_shutdown_read = 8;
inline constexpr u32 socket_extension_revision_3 = 3, capabilities_addresses = 2, capability_open_endpoint = 16;
inline constexpr u32 link_revision = 1;
enum class link_state : u32 { down = 0, probing = 1, ready = 2, conflict = 3 };
struct link_snapshot { u32 revision; link_state state; u64 epoch, changed_at; u32 conflicts, reserved; };
static_assert(sizeof(link_snapshot) == 32);
inline constexpr u32 endpoint_revision = 1;
enum class address_family : u16 { ipv4 = 4, ipv6 = 6 };
// Address bytes are network order; port is a host-order integer like v2 open.
struct endpoint { u32 revision; address_family family; u16 port; u8 address[16]; };
static_assert(sizeof(endpoint) == 24 && __builtin_offsetof(endpoint, address) == 8);
inline constexpr u8 static_ipv6[16] = {0xfd, 0, 0, 2, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x15};
inline constexpr u8 permitted_ipv6[16] = {0xfd, 0, 0, 2, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 2};
inline constexpr u32 readiness_page_revision = 1, readiness_page_bytes = 4096;
inline constexpr u32 ready_read = 1, ready_write = 2, ready_eof = 4, ready_error = 8;
inline constexpr u32 ready_write_closed = 16, ready_connecting = 32;
inline constexpr u32 ready_all = 63, ready_read_closed = 64, ready_extended_all = 127;
struct message {
    u32 version;
    operation action;
    u64 sequence, object, deadline;
    i64 result;
    u32 address;
    u16 port;
    protocol transport;
    u32 length, flags;
    u64 reserved;
    u8 data[payload_bytes];
};
struct information {
    u32 sessions, connections, max_sessions, max_connections;
    u32 max_payload, max_per_session, udp_dropped, reserved;
};
struct config_snapshot {
    u32 revision;
    network_mode mode;
    u64 epoch;
    u32 capabilities, address, mask, gateway, resolver, tickets;
    u64 reserved;
};
struct config_request { u32 revision; network_mode mode; u64 expected_epoch; };
struct resolve_reply { u64 epoch, expiry; u32 address, reserved; };
struct capability_snapshot { u32 revision, flags; u64 reserved; };
// A level snapshot: generation changes when an observed snapshot changes. It
// is not an edge count, a subscription or a reservation of readable bytes.
struct readiness_snapshot {
    u64 generation;
    u32 events, readable_bytes, writable_bytes, reserved;
    i64 error;
};
// Server-created read/write/delegate grant without manage rights. The client
// receives only read_mapping: service exit cannot unmap its retained page.
struct readiness_binding {
    u32 revision, bytes;
    u64 grant, session_generation, reserved;
};
struct readiness_record { u64 handle; readiness_snapshot ready; i64 result; };
struct readiness_page {
    u64 sequence;
    u32 revision, count;
    u64 session_generation, sampled_ns;
    readiness_record records[connections_per_session];
};
static_assert(sizeof(readiness_binding) == 32 && sizeof(readiness_record) == 48);
static_assert(sizeof(readiness_page) == 128 && __builtin_offsetof(readiness_page, records) == 32);
static_assert(__builtin_offsetof(message, data) == header_bytes);
static_assert(sizeof(message) == header_bytes + payload_bytes && sizeof(information) == 32);
static_assert(sizeof(config_snapshot) == 48 && __builtin_offsetof(config_snapshot, epoch) == 8 &&
              __builtin_offsetof(config_snapshot, reserved) == 40);
static_assert(sizeof(config_request) == 16 && __builtin_offsetof(config_request, expected_epoch) == 8);
static_assert(sizeof(resolve_reply) == 24 && __builtin_offsetof(resolve_reply, address) == 16);
static_assert(sizeof(capability_snapshot) == 16);
static_assert(sizeof(lease_snapshot) == 96 && __builtin_offsetof(lease_snapshot, epoch) == 16 &&
              __builtin_offsetof(lease_snapshot, server) == 56);
static_assert(sizeof(readiness_snapshot) == 32 && __builtin_offsetof(readiness_snapshot, error) == 24);
}
