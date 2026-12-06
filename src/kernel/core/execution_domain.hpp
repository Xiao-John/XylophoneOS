// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <xos/execution_domain_abi.hpp>

namespace xos {
// ISA-neutral identities and lifecycle; register frames stay in arch code.
struct execution_binding {
    u64 id, controller, controller_generation, broker, broker_generation;
    u64 target, target_generation, tid, token, timeout_ns, deadline_ns, copied;
    bool confirmed, trapped, delivered;
};
struct execution_bindings {
    execution_binding slots[execution_domain::bindings_system]{};
    u64 next_id = 1, next_token = 1;
    execution_binding* find(u64 id) {
        for (auto& item : slots) if (item.id && item.id == id) return &item;
        return nullptr;
    }
    execution_binding* target(u64 pid) {
        for (auto& item : slots) if (item.id && item.target == pid) return &item;
        return nullptr;
    }
    bool actor(u64 pid) const {
        for (const auto& item : slots)
            if (item.id && (item.controller == pid || item.broker == pid)) return true;
        return false;
    }
    execution_binding* reserve(u64 broker) {
        u32 count = 0;
        for (const auto& item : slots) if (item.id && item.broker == broker) ++count;
        if (count == execution_domain::bindings_per_broker || next_id >= (u64{1} << 63)) return nullptr;
        for (auto& item : slots) if (!item.id) { item = {}; item.id = next_id++; return &item; }
        return nullptr;
    }
    u64 issue_token() { return next_token < (u64{1} << 63) ? next_token++ : 0; }
};
}
