// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <xos/interactium_control_abi.hpp>
#include <xos/process_abi.hpp>

namespace xos::interactium {
struct admission_ticket {
    u64 value = 0;
    bool activate = false;
    explicit operator bool() const { return value != 0; }
};

// Only the authenticated private controller invokes authorize/revoke. Admission
// is tied to one exact process image; a PID alone never grants a window session.
class admission_table {
    struct grant {
        u64 issuer = 0, pid = 0, generation = 0, value = 0;
        bool attached = false, activation = false;
    };
    grant grants_[control_wire::admission_capacity]{};
    u64 next_ = 1;
public:
    i64 authorize(u64 issuer, u64 pid, u64 generation, control_wire::client_role role, u32 flags) {
        using namespace control_wire;
        if (!issuer || !pid || !generation || (flags & ~launch_activation) ||
            (role != client_role::application && role != client_role::desktop)) return process_error_invalid;
        for (const auto& item : grants_) if (item.pid == pid) return process_error_busy;
        const u32 begin = role == client_role::desktop ? 0 : 1;
        const u32 end = role == client_role::desktop ? 1 : admission_capacity;
        if (!next_) return process_error_resources;
        for (u32 i = begin; i < end; ++i) {
            if (grants_[i].pid) continue;
            grants_[i] = {issuer, pid, generation, next_++, false, (flags & launch_activation) != 0};
            return 0;
        }
        return process_error_resources;
    }
    i64 revoke(u64 issuer, u64 pid, u64 generation) {
        if (!issuer || !pid || !generation) return process_error_invalid;
        for (auto& item : grants_) {
            if (item.pid != pid || item.generation != generation) continue;
            if (issuer != 1 && item.issuer != issuer) return process_error_denied;
            item = {};
            return 0;
        }
        return process_error_denied;
    }
    admission_ticket attach(u64 pid, u64 generation) {
        for (auto& item : grants_) {
            if (item.pid != pid || item.generation != generation || item.attached) continue;
            item.attached = true;
            const admission_ticket result{item.value, item.activation};
            // Reconnecting cannot mint another activation from the same launch.
            item.activation = false;
            return result;
        }
        return {};
    }
    bool valid(admission_ticket ticket) const {
        if (!ticket) return false;
        for (const auto& item : grants_) if (item.value == ticket.value && item.attached) return true;
        return false;
    }
    void release(admission_ticket ticket) {
        if (!ticket) return;
        for (auto& item : grants_) if (item.value == ticket.value) item.attached = false;
    }
    void revoke_issuer(u64 issuer) {
        for (auto& item : grants_) if (item.issuer == issuer) item = {};
    }
    void clear() { for (auto& item : grants_) item = {}; }
};
}
