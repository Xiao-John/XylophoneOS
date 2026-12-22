// SPDX-License-Identifier: LicenseRef-MITNC-1.0
// Exercise the production service core with deterministic stack/resolver ports.
#include "network/service_core.hpp"
#include <cassert>
#include <cstdio>
#include <cstring>

using namespace xos;
using namespace xos::net2;
using xos::user::network::resolver_completion;
using xos::user::network::service_core;

namespace {
struct fake_resolver {
    u64 tokens[16]{};
    resolver_completion callbacks[16]{};
    void* owners[16]{};
    u32 started = 0, cancelled = 0;
    static void configure(void*, u32) {}
    static i64 start(void* context, const char*, u64 token, resolver_completion callback, void* owner) {
        auto& self = *static_cast<fake_resolver*>(context);
        assert(self.started < 16);
        self.tokens[self.started] = token;
        self.callbacks[self.started] = callback;
        self.owners[self.started++] = owner;
        return 0;
    }
    static void cancel(void* context, u64) { ++static_cast<fake_resolver*>(context)->cancelled; }
    void complete(u32 index, u64 now) {
        callbacks[index](owners[index], tokens[index], 0, permitted_address, now + 10'000'000'000ull, now);
    }
};
struct fixture {
    fake_resolver resolver{};
    service_core core{};
    u64 sequences[session_limit]{};
    u32 slots[client_sessions]{};
    u32 controller = 0;
    u64 now = 1'000'000'000ull;
    explicit fixture(bool grouped = false) {
        xos::user::network::stack_api stack{};
        stack.dropped = [](void*) -> u32 { return 0; };
        core.initialize(77, stack, {&resolver, fake_resolver::configure, fake_resolver::start, fake_resolver::cancel},
                        permitted_address);
        for (u32 i = 0; i < client_sessions; ++i) {
            const u64 domain = grouped && i < sessions_per_domain ? 1000 : 2000 + i;
            const auto result = core.attach(101 + i, now, &domain, 1); assert(result == i); slots[i] = static_cast<u32>(result);
        }
        assert(core.attach(101 + client_sessions, now) == resources);
        const auto result = core.attach(77, now); assert(result == client_sessions);
        controller = static_cast<u32>(result);
        const auto info = core.resource_information();
        assert(info.sessions == session_limit && info.max_sessions == client_sessions && info.max_connections == connection_limit);
    }
    message dispatch(u32 slot, operation op, u64 object = 0) {
        message in{}, out{};
        in.version = version; in.action = op; in.sequence = ++sequences[slot];
        in.deadline = now + 1'000'000'000ull; in.object = object;
        if (op == operation::resolve_start) {
            constexpr char name[] = "ticket.test";
            in.length = sizeof(name) - 1;
            std::memcpy(in.data, name, in.length);
        }
        assert(core.dispatch(slot, in, header_bytes + in.length, now, out));
        return out;
    }
    u32 ticket_count() {
        const auto out = dispatch(controller, operation::configuration);
        assert(!out.result && out.length == sizeof(config_snapshot));
        config_snapshot value{}; std::memcpy(&value, out.data, sizeof(value));
        assert(value.revision == 1 && value.mode == network_mode::static_direct);
        return value.tickets;
    }
};
}

int main() {
    static_assert(client_sessions == 12 && session_limit == 13 && dns_ticket_capacity == 4);
    static_assert(sizeof(readiness_page) == 128 && connections_per_session == 2);
    fixture f;
    u64 tokens[client_sessions]{};
    for (u32 i = 0; i < 4; ++i) {
        auto response = f.dispatch(f.slots[i], operation::resolve_start);
        assert(!response.result && response.object);
        tokens[i] = response.object;
        assert(f.ticket_count() == i + 1);
    }
    assert(f.ticket_count() == 4);
    auto denial = f.dispatch(f.slots[4], operation::resolve_start);
    assert(denial.result == resources && !denial.object && f.resolver.started == 4 && f.ticket_count() == 4);
    f.resolver.complete(0, f.now);
    assert(f.ticket_count() == 4); // Completed but not yet consumed is still retained.
    assert(f.dispatch(f.slots[4], operation::resolve_start).result == resources);
    auto foreign = f.dispatch(f.slots[5], operation::resolve_result, tokens[0]);
    assert(foreign.result == denied);
    auto consumed = f.dispatch(f.slots[0], operation::resolve_result, tokens[0]);
    assert(!consumed.result && consumed.length == sizeof(resolve_reply) && f.ticket_count() == 3);
    auto fifth = f.dispatch(f.slots[4], operation::resolve_start);
    assert(!fifth.result && fifth.object == 5 && f.ticket_count() == 4);
    f.now += 1'000'000'000ull;
    f.core.expire(f.now);
    assert(f.ticket_count() == 4); // Timeout also retains the result until retired.
    assert(f.dispatch(f.slots[5], operation::resolve_start).result == resources);
    assert(!f.dispatch(f.slots[1], operation::resolve_cancel, tokens[1]).result && f.ticket_count() == 3);
    auto sixth = f.dispatch(f.slots[5], operation::resolve_start);
    assert(!sixth.result && sixth.object == 6 && f.ticket_count() == 4);
    f.core.detach(f.slots[2]);
    assert(f.ticket_count() == 3);
    auto seventh = f.dispatch(f.slots[6], operation::resolve_start);
    assert(!seventh.result && seventh.object == 7 && f.ticket_count() == 4);
    assert(f.dispatch(f.slots[3], operation::resolve_result, tokens[3]).result == timeout);
    assert(f.ticket_count() == 3);
    f.core.shutdown();
    assert(f.core.resource_information().sessions == 0);
    fixture grouped(true);
    const auto first = grouped.dispatch(grouped.slots[0], operation::resolve_start);
    const auto second = grouped.dispatch(grouped.slots[1], operation::resolve_start);
    assert(!first.result && !second.result);
    assert(grouped.dispatch(grouped.slots[2], operation::resolve_start).result == resources);
    assert(!grouped.dispatch(grouped.slots[4], operation::resolve_start).result);
    assert(!grouped.dispatch(grouped.slots[5], operation::resolve_start).result && grouped.ticket_count() == 4);
    grouped.resolver.complete(0, grouped.now);
    assert(grouped.dispatch(grouped.slots[2], operation::resolve_start).result == resources);
    assert(!grouped.dispatch(grouped.slots[0], operation::resolve_result, first.object).result);
    assert(!grouped.dispatch(grouped.slots[2], operation::resolve_start).result);
    grouped.core.shutdown();
    std::puts("PASS Net2 twelve sessions, inherited tree DNS quota and truthful four retained tickets (host ports)");
}
