// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#pragma once
#include <xos/net_service_abi.hpp>

namespace xos::user::network {
inline constexpr u32 egress_rule_limit = 8;
struct egress_rule {
    u32 network, prefix;
    net2::protocol transport;
    u16 first_port, last_port;
    bool resolver_only = false;
};
struct ipv6_egress_rule {
    u8 network[16]; u32 prefix; net2::protocol transport; u16 first_port, last_port;
};
struct egress_policy {
    egress_rule rules[egress_rule_limit];
    u32 count;
    ipv6_egress_rule ipv6_rules[egress_rule_limit]{};
    u32 ipv6_count = 0;
    // Revision 1 profiles predate explicit egress grants. Keep their resolver
    // compatibility without making DNS implicit in a sealed policy.
    bool unrestricted_dns = false;
};
inline constexpr bool ipv6_prefix_matches(const u8* address, const u8* network, u32 prefix) {
    if (prefix > 128) return false;
    for (u32 i = 0; i < 16; ++i) {
        const u32 bits = prefix > i * 8 ? (prefix - i * 8 < 8 ? prefix - i * 8 : 8) : 0;
        const u8 mask = static_cast<u8>(0xffu << (8 - bits));
        if ((address[i] & mask) != network[i]) return false;
    }
    return true;
}
inline constexpr u32 prefix_mask(u32 prefix) {
    return prefix == 0 ? 0 : prefix <= 32 ? ~u32{0} << (32 - prefix) : 0;
}
inline constexpr bool valid_egress_policy(const egress_policy& policy) {
    if (policy.count > egress_rule_limit || policy.ipv6_count > egress_rule_limit) return false;
    for (u32 i = 0; i < policy.count; ++i) {
        const auto& rule = policy.rules[i];
        if (rule.resolver_only && (rule.prefix != 32 || !net2::unicast_ipv4(rule.network) ||
            rule.transport != net2::protocol::udp || rule.first_port != 53 || rule.last_port != 53)) return false;
        if (rule.prefix > 32 || (rule.network & ~prefix_mask(rule.prefix)) ||
            (rule.transport != net2::protocol::tcp && rule.transport != net2::protocol::udp) ||
            !rule.first_port || rule.first_port > rule.last_port) return false;
    }
    for (u32 i = 0; i < policy.ipv6_count; ++i) {
        const auto& rule = policy.ipv6_rules[i];
        if (!ipv6_prefix_matches(rule.network, rule.network, rule.prefix) ||
            (rule.transport != net2::protocol::tcp && rule.transport != net2::protocol::udp) ||
            !rule.first_port || rule.first_port > rule.last_port) return false;
    }
    return true;
}
inline constexpr egress_policy default_egress_policy{{
    {net2::permitted_address, 32, net2::protocol::tcp, 1, 65535},
    {net2::permitted_address, 32, net2::protocol::udp, 1, 65535}}, 2,
    {{{0xfd, 0, 0, 2, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 2}, 128, net2::protocol::tcp, 1, 65535},
     {{0xfd, 0, 0, 2, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 2}, 128, net2::protocol::udp, 1, 65535}}, 2, true};
static_assert(valid_egress_policy(default_egress_policy));

// This policy is installation authority, never data received from DNS/DHCP.
// DHCP endpoints belong exclusively to the service's private control PCB.
inline constexpr bool egress_permitted(const egress_policy& policy, u32 address,
                                       net2::protocol transport, u16 port) {
    if (!valid_egress_policy(policy) || !port || !address || address == ~u32{0} ||
        (address >> 24) == 0 || (address >> 24) == 127 || (address >> 28) >= 14 ||
        (transport == net2::protocol::udp && (port == 67 || port == 68))) return false;
    for (u32 i = 0; i < policy.count; ++i) {
        const auto& rule = policy.rules[i];
        if (!rule.resolver_only && transport == rule.transport && port >= rule.first_port && port <= rule.last_port &&
            (address & prefix_mask(rule.prefix)) == rule.network) return true;
    }
    return false;
}
inline constexpr bool egress_permitted(const egress_policy& policy, const net2::endpoint& peer,
                                       net2::protocol transport) {
    if (peer.revision != net2::endpoint_revision || !peer.port) return false;
    if (peer.family == net2::address_family::ipv4) {
        for (u32 i = 4; i < 16; ++i) if (peer.address[i]) return false;
        const u32 address = (u32(peer.address[0]) << 24) | (u32(peer.address[1]) << 16) |
                            (u32(peer.address[2]) << 8) | peer.address[3];
        return egress_permitted(policy, address, transport, peer.port);
    }
    // No scoped, mapped, multicast, loopback or DHCPv6 destination authority.
    if (!valid_egress_policy(policy) || peer.family != net2::address_family::ipv6 ||
        ((peer.address[0] & 0xe0) != 0x20 && (peer.address[0] & 0xfe) != 0xfc) ||
        (transport == net2::protocol::udp && (peer.port == 546 || peer.port == 547))) return false;
    for (u32 i = 0; i < policy.ipv6_count; ++i) {
        const auto& rule = policy.ipv6_rules[i];
        if (transport == rule.transport && peer.port >= rule.first_port && peer.port <= rule.last_port &&
            ipv6_prefix_matches(peer.address, rule.network, rule.prefix)) return true;
    }
    return false;
}

inline constexpr bool dns_egress_permitted(const egress_policy& policy, u32 resolver) {
    if (!valid_egress_policy(policy) || !net2::unicast_ipv4(resolver)) return false;
    if (policy.unrestricted_dns || egress_permitted(policy, resolver, net2::protocol::udp, 53)) return true;
    for (u32 i = 0; i < policy.count; ++i) {
        const auto& rule = policy.rules[i];
        if (rule.resolver_only && rule.network == resolver) return true;
    }
    return false;
}

}
