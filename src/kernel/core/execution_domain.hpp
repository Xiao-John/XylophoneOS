// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <xos/execution_domain_abi.hpp>

namespace xos {
// ISA-neutral identities and lifecycle; register frames stay in arch code.
struct execution_binding {
    u64 id, controller, controller_generation, broker, broker_generation;
    u64 target, target_generation, timeout_ns;
    u32 contexts = 1;
    bool confirmed, multiple_contexts;
};
// Stored with its owning thread. A binding owns policy and identities; each
// admitted context owns a preallocated request and its own copy/deadline state.
struct execution_request {
    u64 binding = 0, token = 0, deadline_ns = 0, copied = 0;
    u64 prepared_from = 0;
    bool trapped = false, delivered = false, borrowed_memory = false;
    bool capture(u64 next_token, u64 now, u64 timeout) {
        if (!binding || trapped || !next_token || now > ~u64{0} - timeout) return false;
        token = next_token; deadline_ns = now + timeout; copied = 0;
        trapped = true; delivered = false;
        return true;
    }
    void resume() {
        token = deadline_ns = copied = 0;
        trapped = delivered = false;
    }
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
