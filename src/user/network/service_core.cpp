// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include "service_core.hpp"

namespace xos::user::network {
using namespace net2;
namespace {
bool normalize_name(const u8* input, u32 length, char (&name)[dns_name_limit + 1]) {
    if (!length || length > dns_name_limit + 1) return false;
    if (input[length - 1] == '.') --length;
    if (!length || length > dns_name_limit) return false;
    u32 label_length = 0;
    bool has_letter = false;
    for (u32 i = 0; i < length; ++i) {
        u8 character = input[i];
        if (character >= 'A' && character <= 'Z') character += 'a' - 'A';
        const bool letter = character >= 'a' && character <= 'z';
        const bool digit = character >= '0' && character <= '9';
        if (character == '.') {
            if (!label_length || name[i - 1] == '-') return false;
            label_length = 0;
        } else {
            if ((!letter && !digit && (character != '-' || !label_length)) || ++label_length > 63) return false;
            has_letter |= letter;
        }
        name[i] = static_cast<char>(character);
    }
    return label_length && name[length - 1] != '-' && has_letter;
}
}

void service_core::initialize(u64 controller, const stack_api& stack, const resolver_api& resolver,
                              u32 configured_resolver, const egress_policy& policy, u32 secondary_resolver) {
    policy_ = valid_egress_policy(policy) ? policy : egress_policy{};
    controller_ = controller; stack_ = stack; resolver_ = resolver;
    if (valid_static_resolver(configured_resolver) && resolver_.configure &&
        (!secondary_resolver || (valid_static_resolver(secondary_resolver) &&
         secondary_resolver != configured_resolver && resolver_.configure_pair))) {
        resolver_address_ = configured_resolver;
        secondary_resolver_ = secondary_resolver;
        configure_resolvers(true);
        mode_ = network_mode::static_direct;
    }
}
void service_core::configure_resolvers(bool enabled) {
    if (resolver_.configure_pair)
        resolver_.configure_pair(resolver_.context, enabled ? resolver_address_ : 0,
                                 enabled ? secondary_resolver_ : 0);
    else if (resolver_.configure) resolver_.configure(resolver_.context, enabled ? resolver_address_ : 0);
}
void service_core::enable_dhcp() {
    mode_ = network_mode::dhcp;
    address_ = mask_ = gateway_ = resolver_address_ = secondary_resolver_ = 0;
    configure_resolvers(false);
}
bool service_core::publish_static_link(bool online) {
    if (mode_ == network_mode::dhcp || config_epoch_ == ~u64{0}) return false;
    for (u32 slot = 0; slot < client_sessions; ++slot) detach(slot);
    link_online_ = online; ++config_epoch_;
    configure_resolvers(online && mode_ == network_mode::static_direct);
    return true;
}
bool service_core::publish_dhcp(u32 address, u32 mask, u32 gateway, u32 resolver, u32 secondary_resolver) {
    if (mode_ != network_mode::dhcp || config_epoch_ == ~u64{0}) return false;
    if (address ? !valid_lease_configuration(address, mask, gateway, resolver) : (mask || gateway || resolver)) return false;
    if (secondary_resolver && (!resolver || secondary_resolver == resolver || !resolver_.configure_pair ||
        !valid_lease_configuration(address, mask, gateway, secondary_resolver))) return false;
    // Controller owns a separate slot; every application transport/generation,
    // socket and DNS ticket belongs to the retiring configuration epoch.
    for (u32 slot = 0; slot < client_sessions; ++slot) detach(slot);
    address_ = address; mask_ = mask; gateway_ = gateway; resolver_address_ = resolver;
    secondary_resolver_ = secondary_resolver;
    ++config_epoch_;
    configure_resolvers(address != 0);
    return true;
}
information service_core::resource_information() const {
    return {session_count(), connection_count(), client_sessions, connection_limit,
            payload_bytes, connections_per_session, stack_.dropped(stack_.context), 0};
}
u32 service_core::session_count() const {
    u32 count = 0; for (const auto& item : sessions_) if (item.peer) ++count; return count;
}
u32 service_core::connection_count() const {
    u32 count = 0; for (const auto& item : connections_) if (item.handle) ++count; return count;
}
bool service_core::alive(u32 slot) const { return slot < session_limit && sessions_[slot].peer; }
u64 service_core::peer(u32 slot) const { return alive(slot) ? sessions_[slot].peer : 0; }
u64 service_core::generation(u32 slot) const { return alive(slot) ? sessions_[slot].generation : 0; }
bool service_core::domain_admits(const session& candidate, quota kind) const {
    if (candidate.peer == controller_) return true;
    const u32 limit = kind == quota::sessions ? sessions_per_domain :
        kind == quota::connections ? connections_per_domain : dns_tickets_per_domain;
    // All unbudgeted peers share one conservative bucket, never a PID bucket.
    for (u32 domain = 0; domain < (candidate.domain_count ? candidate.domain_count : 1); ++domain) {
        const u64 id = candidate.domain_count ? candidate.domains[domain] : 0;
        u32 used = 0;
        for (u32 slot = 0; slot < client_sessions; ++slot) {
            const auto& member = sessions_[slot];
            if (!member.peer) continue;
            bool matches = !id && !member.domain_count;
            for (u32 i = 0; i < member.domain_count; ++i) matches |= member.domains[i] == id;
            if (!matches) continue;
            if (kind == quota::sessions) ++used;
            else if (kind == quota::tickets) used += tickets_[slot].id != 0;
            else for (const auto& entry : connections_)
                used += (entry.handle || entry.retiring) && entry.owner == slot;
        }
        if (used >= limit) return false;
    }
    return true;
}
i64 service_core::attach(u64 peer_pid, u64 now, const u64* domains, u32 domain_count) {
    if (!peer_pid || stopping_) return closed;
    if (domain_count > ipc_peer_budget_max_domains || (domain_count && !domains)) return invalid;
    session candidate{}; candidate.peer = peer_pid; candidate.domain_count = domain_count;
    for (u32 i = 0; i < domain_count; ++i) {
        if (!domains[i] || (i && domains[i] <= domains[i - 1])) return invalid;
        candidate.domains[i] = domains[i];
    }
    if (!next_generation_) return resources;
    for (const auto revoked : revoked_) if (revoked == peer_pid) return denied;
    for (const auto& item : sessions_) if (item.peer == peer_pid) return resources;
    reap_retired();
    if (!domain_admits(candidate, quota::sessions)) return resources;
    const u32 first = peer_pid == controller_ ? client_sessions : 0;
    const u32 end = peer_pid == controller_ ? session_limit : client_sessions;
    for (u32 i = first; i < end; ++i) if (!sessions_[i].peer) {
        candidate.last_active = now; candidate.generation = next_generation_++;
        sessions_[i] = candidate; return i;
    }
    return resources;
}
void service_core::reap_retired() {
    for (u32 i = 0; i < connection_limit; ++i)
        if (connections_[i].retiring && (!stack_.pending_close || !stack_.pending_close(stack_.context, i)))
            connections_[i] = {};
}
void service_core::release(u32 slot) {
    if (connections_[slot].handle || connections_[slot].retiring) (void)stack_.close(stack_.context, slot, true);
    connections_[slot] = {};
}
void service_core::detach(u32 slot) {
    if (!alive(slot)) return;
    if (slot < client_sessions) retire_ticket(slot);
    for (u32 i = 0; i < connection_limit; ++i)
        if ((connections_[i].handle || connections_[i].retiring) && connections_[i].owner == slot) release(i);
    sessions_[slot] = {};
}
void service_core::expire(u64 now) {
    reap_retired();
    for (u32 i = 0; i < session_limit; ++i)
        if (alive(i) && now >= sessions_[i].last_active && now - sessions_[i].last_active >= idle_ns) detach(i);
    for (auto& item : tickets_) {
        if (!item.id || item.result != would_block || now < item.deadline) continue;
        resolver_.cancel(resolver_.context, item.id);
        item.result = timeout;
    }
}
void service_core::shutdown() { for (u32 i = 0; i < session_limit; ++i) detach(i); }
i64 service_core::capture_readiness(u32 slot, readiness_page& page, u64 now) {
    page = {}; page.revision = readiness_page_revision; page.sampled_ns = now;
    page.session_generation = generation(slot);
    if (!alive(slot) || slot >= client_sessions || !stack_.readiness) return closed;
    for (u32 i = 0; i < connection_limit; ++i) {
        if (!connections_[i].handle || connections_[i].owner != slot) continue;
        if (page.count >= connections_per_session) return resources;
        auto& item = page.records[page.count++];
        item.handle = connections_[i].handle;
        item.result = stack_.readiness(stack_.context, i, item.ready);
    }
    return 0;
}
i64 service_core::find_connection(u32 owner, u64 handle) const {
    if (!handle) return invalid;
    for (u32 i = 0; i < connection_limit; ++i)
        if (connections_[i].handle == handle)
            return connections_[i].owner == owner ? static_cast<i64>(i) : denied;
    return closed;
}

void service_core::retire_ticket(u32 slot) {
    auto& item = tickets_[slot];
    if (item.id && item.result == would_block) resolver_.cancel(resolver_.context, item.id);
    item = {};
}

void service_core::complete_ticket(void* context, u64 id, i64 result, u32 address, u64 expiry, u64 received) {
    auto& self = *static_cast<service_core*>(context);
    for (u32 owner = 0; owner < client_sessions; ++owner) {
        auto& item = self.tickets_[owner];
        if (item.id != id || item.generation != self.generation(owner) || item.epoch != self.config_epoch_ ||
            item.result != would_block) continue;
        item.result = received >= item.deadline ? timeout : result;
        item.address = address;
        item.expiry = expiry;
        return;
    }
}

bool service_core::resolve(u32 slot, const message& input, u64 now, message& output) {
    if (!resolver_.start) { output.result = unsupported; return true; }
    if (input.action == operation::configuration || input.action == operation::configure) {
        if (input.object) { output.result = invalid; return true; }
        u32 count = 0;
        for (const auto& item : tickets_) if (item.id) ++count;
        if (input.action == operation::configure) {
            if (sessions_[slot].peer != controller_) { output.result = denied; return true; }
            if (mode_ == network_mode::dhcp) { output.result = unsupported; return true; }
            if (input.length != sizeof(config_request)) { output.result = invalid; return true; }
            config_request requested{};
            __builtin_memcpy(&requested, input.data, sizeof(requested));
            if (requested.revision != configuration_revision ||
                (requested.mode != network_mode::disabled && requested.mode != network_mode::static_direct)) {
                output.result = invalid; return true;
            }
            if (requested.expected_epoch != config_epoch_) { output.result = config_changed; return true; }
            if (count || connection_count() || config_epoch_ == ~u64{0}) { output.result = resources; return true; }
            configure_resolvers(requested.mode == network_mode::static_direct);
            mode_ = requested.mode;
            ++config_epoch_;
        }
        const config_snapshot snapshot{configuration_revision, mode_, config_epoch_, resolve_in_a, address_,
                                       mask_, gateway_,
                                       mode_ != network_mode::disabled ? resolver_address_ : 0, count, 0};
        __builtin_memcpy(output.data, &snapshot, sizeof(snapshot));
        output.length = sizeof(snapshot);
        return true;
    }
    if (slot >= client_sessions) { output.result = denied; return true; }
    auto& item = tickets_[slot];
    if (input.action == operation::resolve_start) {
        if (!link_online_ || mode_ == network_mode::disabled || !resolver_address_) { output.result = closed; return true; }
        char name[dns_name_limit + 1]{};
        if (input.object || !normalize_name(input.data, input.length, name)) { output.result = invalid; return true; }
        if (!dns_egress_permitted(policy_, resolver_address_) ||
            (secondary_resolver_ && !dns_egress_permitted(policy_, secondary_resolver_))) {
            output.result = denied; return true;
        }
        // Count every outstanding ticket, including completed or expired
        // results that have not been consumed or cancelled. Older clients
        // validate the configuration count against their four-session limit.
        u32 count = 0;
        for (const auto& current : tickets_) if (current.id) ++count;
        if (item.id || !next_ticket_ || count >= dns_ticket_capacity || !domain_admits(sessions_[slot], quota::tickets)) { output.result = resources; return true; }
        item = {next_ticket_++, generation(slot), config_epoch_, input.deadline, 0, would_block, 0};
        output.result = resolver_.start(resolver_.context, name, item.id, complete_ticket, this);
        if (output.result) item = {};
        else output.object = item.id;
        return true;
    }
    if (!input.object) { output.result = invalid; return true; }
    if (input.object != item.id) {
        output.result = closed;
        for (const auto& other : tickets_) if (other.id == input.object) { output.result = denied; break; }
        return true;
    }
    if (input.action == operation::resolve_cancel) { retire_ticket(slot); return true; }
    if (now >= item.deadline) output.result = timeout;
    else if (item.result == 0 && item.expiry && now >= item.expiry) output.result = dns_expired;
    else output.result = item.result;
    if (output.result == would_block) return true;
    if (!output.result) {
        const resolve_reply resolved{item.epoch, item.expiry, item.address, 0};
        __builtin_memcpy(output.data, &resolved, sizeof(resolved));
        output.length = sizeof(resolved);
    }
    retire_ticket(slot);
    return true;
}

bool service_core::dispatch(u32 slot, const message& input, u32 bytes, u64 now, message& output) {
    output = {};
    if (!alive(slot) || bytes < header_bytes || input.version != version ||
        input.reserved || input.result || input.length > payload_bytes ||
        bytes != header_bytes + input.length || !input.sequence ||
        sessions_[slot].last_sequence == ~u64{0} || input.sequence != sessions_[slot].last_sequence + 1) return false;
    sessions_[slot].last_sequence = input.sequence;
    sessions_[slot].last_active = now;
    output.version = version; output.action = input.action; output.sequence = input.sequence;
    const bool assigns_object = input.action == operation::open || input.action == operation::open_endpoint || input.action == operation::resolve_start;
    output.object = assigns_object ? 0 : input.object;
    if (!input.deadline || input.deadline <= now || input.deadline - now > max_request_ns) {
        output.result = timeout; return true;
    }
    const bool endpoint_open = input.action == operation::open_endpoint;
    const bool opening = input.action == operation::open || endpoint_open;
    if ((!opening && (input.address || input.port || input.transport != protocol::none)) ||
        (input.action != operation::send && input.action != operation::configure &&
         input.action != operation::resolve_start && !endpoint_open && input.length) ||
        (input.action != operation::receive &&
         !(input.action == operation::capabilities && (input.flags == capabilities_extended || input.flags == capabilities_addresses)) && input.flags)) {
        output.result = invalid; return true;
    }
    if (input.action == operation::information) {
        if (input.object) { output.result = invalid; return true; }
        const auto info = resource_information();
        __builtin_memcpy(output.data, &info, sizeof(info));
        output.length = sizeof(info); return true;
    }
    if (input.action == operation::stop || input.action == operation::revoke_peer) {
        if (sessions_[slot].peer != controller_) { output.result = denied; return true; }
        if (input.action == operation::stop) {
            if (input.object) output.result = invalid; else stopping_ = true;
            return true;
        }
        if (!input.object || input.object == controller_) { output.result = invalid; return true; }
        u32 free = 16;
        for (u32 i = 0; i < 16; ++i) {
            if (revoked_[i] == input.object) { free = i; break; }
            if (!revoked_[i]) free = i;
        }
        if (free == 16) { output.result = resources; return true; }
        revoked_[free] = input.object;
        for (u32 i = 0; i < session_limit; ++i) if (sessions_[i].peer == input.object) detach(i);
        return true;
    }
    if (stopping_) { output.result = closed; return true; }
    if (input.action == operation::link_status) {
        if (input.object) { output.result = invalid; return true; }
        link_snapshot value{};
        output.result = stack_.link_status ? stack_.link_status(stack_.context, value) : unsupported;
        if (!output.result) { __builtin_memcpy(output.data, &value, sizeof(value)); output.length = sizeof(value); }
        return true;
    }
    if (input.action == operation::capabilities) {
        if (input.object) { output.result = invalid; return true; }
        const bool addresses = input.flags == capabilities_addresses;
        const bool extended = input.flags == capabilities_extended || addresses;
        const capability_snapshot capabilities{addresses ? socket_extension_revision_3 :
            extended ? socket_extension_revision_2 : socket_extension_revision,
            (stack_.readiness ? capability_readiness : 0) |
            (stack_.shutdown_write ? capability_shutdown_write : 0) |
            (extended && readiness_pages_ ? capability_readiness_page : 0) |
            (extended && stack_.shutdown_read ? capability_shutdown_read : 0) |
            (addresses && stack_.open_endpoint ? capability_open_endpoint : 0), 0};
        __builtin_memcpy(output.data, &capabilities, sizeof(capabilities));
        output.length = sizeof(capabilities);
        return true;
    }
    if (input.action == operation::readiness_bind) {
        if (input.object) output.result = invalid;
        else if (slot >= client_sessions) output.result = denied;
        else if (!readiness_pages_) output.result = unsupported;
        // The transport installs the actual grant after this authorization.
        return true;
    }
    if (input.action == operation::lease_status) {
        if (input.object) { output.result = invalid; return true; }
        lease_snapshot value{};
        output.result = stack_.lease_status ? stack_.lease_status(stack_.context, value) : unsupported;
        if (!output.result) {
            value.epoch = config_epoch_;
            __builtin_memcpy(output.data, &value, sizeof(value)); output.length = sizeof(value);
        }
        return true;
    }
    if (input.action >= operation::configuration && input.action <= operation::resolve_cancel)
        return resolve(slot, input, now, output);
    if (opening) {
        net2::endpoint peer{};
        if (endpoint_open && input.length == sizeof(peer)) __builtin_memcpy(&peer, input.data, sizeof(peer));
        if (input.object || (endpoint_open ? (input.address || input.port || input.length != sizeof(peer) ||
                peer.revision != endpoint_revision || !peer.port ||
                (peer.family != address_family::ipv4 && peer.family != address_family::ipv6)) : !input.port) ||
            (input.transport != protocol::tcp && input.transport != protocol::udp)) {
            output.result = invalid; return true;
        }
        if (endpoint_open && !stack_.open_endpoint) { output.result = unsupported; return true; }
        if (endpoint_open ? !egress_permitted(policy_, peer, input.transport) :
                !egress_permitted(policy_, input.address, input.transport, input.port)) {
            output.result = denied; return true;
        }
        reap_retired();
        u32 owned = 0, free = connection_limit;
        for (u32 i = 0; i < connection_limit; ++i) {
            if (!connections_[i].handle && !connections_[i].retiring) free = i;
            else if (connections_[i].owner == slot) ++owned;
        }
        if (!next_handle_ || owned >= connections_per_session || free == connection_limit ||
            !domain_admits(sessions_[slot], quota::connections)) {
            output.result = resources; return true;
        }
        output.result = endpoint_open ? stack_.open_endpoint(stack_.context, free, input.transport, peer, input.deadline) :
            stack_.open(stack_.context, free, input.transport, input.address, input.port, input.deadline);
        if (output.result) return true;
        connections_[free] = {next_handle_++, slot, false}; output.object = connections_[free].handle;
        output.result = stack_.status(stack_.context, free, output.flags);
        if (output.result) { release(free); output.object = 0; }
        return true;
    }
    if ((static_cast<u32>(input.action) < static_cast<u32>(operation::status) ||
         static_cast<u32>(input.action) > static_cast<u32>(operation::cancel)) &&
        input.action != operation::readiness && input.action != operation::shutdown_write &&
        input.action != operation::shutdown_read) {
        output.result = unsupported; return true;
    }
    const i64 found = find_connection(slot, input.object);
    if (found < 0) { output.result = found; return true; }
    const u32 connection_slot = static_cast<u32>(found);
    switch (input.action) {
    case operation::status:
        output.result = stack_.status(stack_.context, connection_slot, output.flags); break;
    case operation::readiness: {
        readiness_snapshot snapshot{};
        output.result = stack_.readiness ? stack_.readiness(stack_.context, connection_slot, snapshot) : unsupported;
        if (!output.result) {
            snapshot.events &= ready_all; // Legacy op16 layout/bit mask stays stable.
            __builtin_memcpy(output.data, &snapshot, sizeof(snapshot));
            output.length = sizeof(snapshot);
        }
        break;
    }
    case operation::shutdown_write:
        output.result = stack_.shutdown_write ? stack_.shutdown_write(stack_.context, connection_slot) : unsupported;
        break;
    case operation::shutdown_read:
        output.result = stack_.shutdown_read ? stack_.shutdown_read(stack_.context, connection_slot) : unsupported;
        break;
    case operation::send:
        output.result = stack_.send(stack_.context, connection_slot, input.data, input.length); break;
    case operation::receive:
        if (!input.flags || input.flags > payload_bytes) { output.result = invalid; break; }
        output.result = stack_.receive(stack_.context, connection_slot, output.data, input.flags,
                                      output.length, output.flags); break;
    case operation::close:
    case operation::cancel:
        output.result = stack_.close(stack_.context, connection_slot, input.action == operation::cancel);
        if (!output.result) {
            const bool retiring = stack_.pending_close && stack_.pending_close(stack_.context, connection_slot);
            connections_[connection_slot] = {0, slot, retiring};
        }
        break;
    default: output.result = unsupported; break;
    }
    return true;
}
}
