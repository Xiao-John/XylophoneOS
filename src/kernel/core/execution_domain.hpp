// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#pragma once
#include <xos/execution_domain_abi.hpp>

namespace xos {
// A parked context has consumed its syscall token. Its wait is independent of
// the broker's request watchdog and owns a single terminal wake publication.
struct execution_wait {
    u64 address = 0, physical_page = 0, deadline_ns = 0, order = 0;
    i64 wake_value = 0, timeout_value = 0, invalid_value = 0;
    bool parked = false;
    execution_domain::event_kind kind = execution_domain::event_kind::word_wait;
    bool waiting_on_word() const {
        return parked && kind == execution_domain::event_kind::word_wait;
    }
    bool claim() {
        if (!parked) return false;
        parked = false;
        return true;
    }
};
// ISA-neutral identities and lifecycle; register frames stay in arch code.
struct execution_binding {
    u64 id, controller, controller_generation, broker, broker_generation;
    u64 target, target_generation, timeout_ns;
    u32 contexts = 1;
    // Both kinds of reserved process child deny ordinary start and further
    // constructor changes. Only a populated image stage may replace a target.
    bool confirmed, multiple_contexts, process_child, image_stage;
    // Only a reserved child owns a cursor. Identities survive slot reuse.
    // A nonzero stack selects a page view. A private copy always uses zero.
    u64 clone_source = 0, clone_token = 0, copy_cursor = 0, view_stack = 0;
    // Only published views link both live bindings. Each page table owns
    // its references separately, even when the peer has already retired.
    u64 view_peer = 0;
    u64 published_token = 0;
    // A published process child may block its single main context while
    // the broker services its parent. This never admits a second context.
    bool supports_waits() const { return multiple_contexts || (process_child && !image_stage); }
};
// Stored with its owning thread. A binding owns policy and identities; each
// admitted context owns a preallocated request and its own copy/deadline state.
struct execution_request {
    execution_wait wait;
    u64 binding = 0, token = 0, deadline_ns = 0, copied = 0;
    u64 prepared_from = 0;
    bool trapped = false, delivered = false, borrowed_memory = false;
    bool interrupt_requested = false;
    execution_domain::event_kind kind = execution_domain::event_kind::syscall;
    bool capture(u64 next_token, u64 now, u64 timeout,
                 execution_domain::event_kind capture_kind = execution_domain::event_kind::syscall) {
        if (!binding || trapped || !next_token || now > ~u64{0} - timeout) return false;
        token = next_token; deadline_ns = now + timeout; copied = 0;
        trapped = true; delivered = false;
        kind = capture_kind;
        interrupt_requested = false;
        return true;
    }
    void resume() {
        token = deadline_ns = copied = 0;
        trapped = delivered = false;
        kind = execution_domain::event_kind::syscall;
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
    execution_binding* copying_from(u64 binding) {
        for (auto& item : slots) if (item.id && item.clone_source == binding) return &item;
        return nullptr;
    }
    void detach_view(execution_binding& binding) {
        if (!binding.view_peer) return;
        auto* peer = find(binding.view_peer);
        if (peer && peer->view_peer == binding.id) peer->view_peer = 0;
        binding.view_peer = 0;
    }
    bool process_child(u64 pid) {
        const auto* item = target(pid);
        return item && item->process_child;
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
