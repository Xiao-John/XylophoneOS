// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#pragma once
#include "session_wire.hpp"

namespace mobius::session {
// Transport authenticates peers before handing a decoded command to this model.
// Keeping every admitted launch result makes repeated requests side-effect free.
class model {
    struct history_entry {
        record value{};
        error result = error::ok;
    } history_[history_capacity]{};
    u32 slots_[app_capacity]{};
    u32 history_count_ = 0;
    u64 controller_generation_ = 0, desktop_generation_ = 0, last_request_id_ = 0;
    bool ready_ = false;

    response reply(const command& value) const {
        response result{};
        result.action = value.action == operation::hello          ? operation::hello_result
                        : value.action == operation::launch       ? operation::launch_result
                        : value.action == operation::list_running ? operation::running_snapshot
                                                                  : operation::request_result;
        result.request_id = value.request_id;
        result.deadline_ns = value.deadline_ns;
        result.controller_generation = controller_generation_;
        result.desktop_generation = desktop_generation_;
        return result;
    }
    static bool valid_command(const command& value) {
        switch (value.action) {
        case operation::hello:
        case operation::list_running:
            return !value.target && !value.app_id[0];
        case operation::launch:
            return !value.target && valid_text(value.app_id);
        case operation::query_request:
        case operation::close_application:
            return value.target && !value.app_id[0];
        default:
            return false;
        }
    }
    history_entry* find(u64 request_id) {
        for (u32 i = 0; i < history_count_; ++i)
            if (history_[i].value.request_id == request_id)
                return &history_[i];
        return nullptr;
    }
    static void include(response& result, const history_entry& entry) {
        result.result = entry.result;
        result.count = 1;
        result.records[0] = entry.value;
    }

  public:
    model(u64 controller_generation, u64 desktop_generation)
        : controller_generation_(controller_generation), desktop_generation_(desktop_generation) {}
    bool ready() const {
        return ready_;
    }
    u32 active_count() const {
        u32 count = 0;
        for (u32 slot : slots_)
            if (slot)
                ++count;
        return count;
    }
    // The index identifies a stable bounded slot; gaps are possible after exit.
    const record* active(u32 index) const {
        return index < app_capacity && slots_[index] ? &history_[slots_[index] - 1].value : nullptr;
    }
    bool complete(u64 pid, u32 outcome, i64 code, record& changed) {
        if (!pid)
            return false;
        for (u32& slot : slots_) {
            if (!slot)
                continue;
            auto& entry = history_[slot - 1];
            if (entry.value.pid != pid)
                continue;
            entry.value.phase = state::exited;
            entry.value.outcome = outcome;
            entry.value.exit_code = code;
            changed = entry.value;
            slot = 0;
            return true;
        }
        return false;
    }
    template <class backend_type> response handle(const command& value, u64 now, backend_type& backend) {
        response result = reply(value);
        if (!controller_generation_ || !desktop_generation_ ||
            value.controller_generation != controller_generation_ ||
            value.desktop_generation != desktop_generation_) {
            result.result = error::denied;
            return result;
        }
        if (!value.request_id || !value.deadline_ns || value.deadline_ns == ~u64{0} ||
            !valid_command(value)) {
            result.result = error::invalid;
            return result;
        }
        if (const auto* old = find(value.request_id)) {
            if (value.action != operation::launch || !same_text(old->value.app_id, value.app_id)) {
                result.result = error::invalid;
                return result;
            }
            include(result, *old);
            return result;
        }
        if (value.request_id <= last_request_id_) {
            result.result = error::invalid;
            return result;
        }
        last_request_id_ = value.request_id;
        if (value.deadline_ns <= now) {
            result.result = error::timeout;
            return result;
        }
        if (value.deadline_ns - now > operation_budget_ns(value.action)) {
            result.result = error::invalid;
            return result;
        }
        if (value.action == operation::hello) {
            if (ready_) {
                result.result = error::busy;
                return result;
            }
            ready_ = true;
            return result;
        }
        if (!ready_) {
            result.result = error::denied;
            return result;
        }
        if (value.action == operation::query_request) {
            const auto* old = find(value.target);
            if (old)
                include(result, *old);
            else
                result.result = error::not_found;
            return result;
        }
        if (value.action == operation::list_running) {
            for (u32 i = 0; i < app_capacity; ++i) {
                const auto* item = active(i);
                if (item)
                    result.records[result.count++] = *item;
            }
            return result;
        }
        if (value.action == operation::close_application) {
            result.result = error::unsupported;
            return result;
        }
        if (history_count_ == history_capacity) {
            result.result = error::resources;
            return result;
        }
        auto& entry = history_[history_count_++];
        entry.value.request_id = value.request_id;
        entry.value.phase = state::starting;
        for (u32 i = 0; i < app_id_capacity; ++i)
            entry.value.app_id[i] = value.app_id[i];
        u32 available = app_capacity;
        for (u32 i = 0; i < app_capacity; ++i)
            if (!slots_[i]) {
                available = i;
                break;
            }
        if (available == app_capacity)
            entry.result = error::resources;
        else {
            entry.result = backend.launch(value.app_id, entry.value.pid, entry.value.generation);
            if (entry.result == error::ok && (!entry.value.pid || !entry.value.generation))
                entry.result = error::failed;
        }
        if (entry.result == error::ok) {
            entry.value.phase = state::running;
            slots_[available] = history_count_;
        } else {
            entry.value.phase = state::failed;
            entry.value.pid = 0;
            entry.value.generation = 0;
            entry.value.detail = static_cast<i64>(entry.result);
        }
        include(result, entry);
        return result;
    }
};
} // namespace mobius::session
