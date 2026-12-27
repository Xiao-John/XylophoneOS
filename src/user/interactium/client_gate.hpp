// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#pragma once
#include "admission.hpp"
#include "service_loop.hpp"

namespace xos::interactium {
class client_gate {
    service_loop loop_;
    admission_table* admission_ = nullptr;
    admission_ticket ticket_{};
    u64 accepted_at_ = 0, hello_deadline_ = 0;
    u64 closing_deadline_ = 0;
    bool established_ = false;
public:
    explicit client_gate(service& manager, shared_buffer_backend* shared = nullptr) : loop_(manager, shared) {}
    bool active() const { return bool(ticket_); }
    bool connected() const { return active() && loop_.connected(); }
    bool bind(session_transport& transport, admission_table& admission,
              u64 peer, u64 generation, u64 now) {
        if (active() || !peer || !generation || transport.authenticated_owner() != peer ||
            now > ~u64{0} - control_wire::handshake_ns) return false;
        const auto ticket = admission.attach(peer, generation, &transport);
        if (!ticket) return false;
        admission_ = &admission;
        ticket_ = ticket;
        accepted_at_ = now;
        hello_deadline_ = now + control_wire::handshake_ns;
        closing_deadline_ = 0; established_ = false;
        loop_.bind(transport, ticket.activate, &admission, ticket);
        return true;
    }
    void close() {
        if (!active()) return;
        loop_.close();
        admission_->release(ticket_);
        admission_ = nullptr;
        ticket_ = {};
    }
    loop_result step(u64 now) {
        if (!active()) return loop_result::session_closed;
        if (!admission_->valid(ticket_) || now < accepted_at_ ||
            (!established_ && now >= hello_deadline_) || (closing_deadline_ && now >= closing_deadline_)) {
            close();
            return loop_result::session_closed;
        }
        const auto result = loop_.step();
        if (loop_.connected()) established_ = true;
        else if (established_ && !closing_deadline_)
            closing_deadline_ = now > ~u64{0} - control_wire::handshake_ns ? now : now + control_wire::handshake_ns;
        if (result == loop_result::session_closed || result == loop_result::transport_error ||
            result == loop_result::protocol_error) close();
        return result;
    }
};
}
