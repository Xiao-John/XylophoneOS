// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#pragma once
#include "transport.hpp"
#include <xos/interactium_control_abi.hpp>
#include <xos/process_abi.hpp>

namespace xos::interactium {
struct admission_ticket {
    u64 value = 0;
    bool activate = false;
    u64 generation = 0;
    explicit operator bool() const { return value != 0; }
};

struct admission_resource_observation {
    u32 desktop_grants = 0, desktop_limit = 0;
    u32 application_grants = 0, application_limit = 0;
    u32 attached_grants = 0;
    u64 desktop_capacity_denials = 0, application_capacity_denials = 0;
};

// Only the authenticated private controller invokes authorize/revoke. Admission
// is tied to one exact process image; a PID alone never grants a window session.
class admission_table {
    struct grant {
        u64 issuer = 0, pid = 0, generation = 0, value = 0;
        bool attached = false, activation = false;
        const session_transport* transport = nullptr;
        bool live(admission_ticket ticket, u64 owner) const {
            return ticket && attached && value == ticket.value && pid == owner && transport &&
                transport->authenticates_image(pid, generation);
        }
    };
    grant grants_[control_wire::admission_capacity]{};
    static constexpr u32 desktop_slots = 1;
    u64 next_ = 1;
    u64 desktop_capacity_denials_ = 0;
    u64 application_capacity_denials_ = 0;
public:
    admission_resource_observation observe_resources() const {
        admission_resource_observation observation{
            0, desktop_slots, 0, control_wire::admission_capacity - desktop_slots, 0,
            desktop_capacity_denials_, application_capacity_denials_,
        };
        for (u32 i = 0; i < control_wire::admission_capacity; ++i) {
            if (!grants_[i].pid) continue;
            if (i < desktop_slots) ++observation.desktop_grants;
            else ++observation.application_grants;
            if (grants_[i].attached) ++observation.attached_grants;
        }
        return observation;
    }
    i64 authorize(u64 issuer, u64 pid, u64 generation, control_wire::client_role role, u32 flags) {
        using namespace control_wire;
        if (!issuer || !pid || !generation || (flags & ~launch_activation) ||
            (role != client_role::application && role != client_role::desktop)) return process_error_invalid;
        for (const auto& item : grants_) if (item.pid == pid) return process_error_busy;
        const bool desktop = role == client_role::desktop;
        const u32 begin = desktop ? 0 : desktop_slots;
        const u32 end = desktop ? desktop_slots : admission_capacity;
        if (!next_) return process_error_resources;
        for (u32 i = begin; i < end; ++i) {
            if (grants_[i].pid) continue;
            grants_[i] = {issuer, pid, generation, next_++, false, (flags & launch_activation) != 0};
            return 0;
        }
        auto& denials = desktop ? desktop_capacity_denials_ : application_capacity_denials_;
        if (denials != ~u64{0}) ++denials;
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
    admission_ticket attach(u64 pid, u64 generation, const session_transport* transport = nullptr) {
        for (auto& item : grants_) {
            if (item.pid != pid || item.generation != generation || item.attached) continue;
            item.attached = true;
            item.transport = transport;
            const admission_ticket result{item.value, item.activation, item.generation};
            // Reconnecting cannot mint another activation from the same launch.
            item.activation = false;
            return result;
        }
        return {};
    }
    bool desktop(admission_ticket ticket, u64 owner) const {
        return grants_[0].live(ticket, owner);
    }
    bool may_manage(admission_ticket desktop_ticket, u64 desktop_pid, admission_ticket app_ticket,
                    u64 pid, u64 generation) const {
        if (!desktop(desktop_ticket, desktop_pid)) return false;
        for (u32 i = desktop_slots; i < control_wire::admission_capacity; ++i) {
            const auto& item = grants_[i];
            if (item.issuer == grants_[0].issuer && item.generation == generation && item.live(app_ticket, pid))
                return true;
        }
        return false;
    }
    bool valid(admission_ticket ticket) const {
        if (!ticket) return false;
        for (const auto& item : grants_) if (item.value == ticket.value && item.attached) return true;
        return false;
    }
    void release(admission_ticket ticket) {
        if (!ticket) return;
        for (auto& item : grants_) if (item.value == ticket.value) {
            item.attached = false;
            item.transport = nullptr;
        }
    }
    void revoke_issuer(u64 issuer) {
        for (auto& item : grants_) if (item.issuer == issuer) item = {};
    }
    void clear() { for (auto& item : grants_) item = {}; }
};
}
