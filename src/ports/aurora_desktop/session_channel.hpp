// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#pragma once
#include "session_wire.hpp"
#include <xos/interactium_control.hpp>

namespace mobius::session {
inline u64 clock_ns() {
    const auto value = xos::sdk::syscall(xos::sys_clock_monotonic);
    return value > 0 ? u64(value) : 0;
}
class connection {
    xos::u32 incoming_ = 0, outgoing_ = 0;
    u64 peer_ = 0, owner_ = 0, self_generation_ = 0, peer_generation_ = 0;

  public:
    connection() = default;
    connection(const connection&) = delete;
    connection& operator=(const connection&) = delete;
    ~connection() {
        close();
    }
    u64 peer_pid() const {
        return peer_;
    }
    u64 self_generation() const {
        return self_generation_;
    }
    u64 peer_generation() const {
        return peer_generation_;
    }
    xos::u32 incoming() const {
        return incoming_;
    }
    xos::u32 outgoing() const {
        return outgoing_;
    }
    void close() {
        if (incoming_)
            (void)xos::sdk::channel_close(incoming_);
        if (outgoing_)
            (void)xos::sdk::channel_close(outgoing_);
        incoming_ = outgoing_ = 0;
        peer_ = owner_ = self_generation_ = peer_generation_ = 0;
    }
    bool live() const {
        using namespace xos;
        observe_native::snapshot peer{}, self{};
        return interactium::control_detail::pair_matches(incoming_, outgoing_, peer_, owner_) &&
               interactium::control_detail::observe(observe_native::query::service, incoming_, peer, peer_) ==
                   observe_native::result::ok &&
               peer.image_generation == peer_generation_ && !(peer.flags & observe_native::flag_closing) &&
               interactium::control_detail::observe(observe_native::query::process, 0, self) ==
                   observe_native::result::ok &&
               self.image_generation == self_generation_;
    }
    static i64 prepare(u64 child, void* context) {
        using namespace xos;
        auto& c = *static_cast<connection*>(context);
        if (c.peer_ || c.incoming_ || c.outgoing_)
            return process_error_state;
        observe_native::snapshot self{}, target{};
        if (interactium::control_detail::observe(observe_native::query::process, 0, self) !=
                observe_native::result::ok ||
            interactium::control_detail::observe(observe_native::query::process, child, target) !=
                observe_native::result::ok ||
            target.parent_pid != self.pid || target.process_state != observe_native::state::building)
            return process_error_denied;
        c.peer_ = child;
        c.owner_ = self.pid;
        c.self_generation_ = self.image_generation;
        c.peer_generation_ = target.image_generation;
        const channel_create requests{channel_version, sizeof(channel_create), child,
                                      self.pid,        sizeof(request_frame),  0};
        i64 opened = sdk::channel_open_extended(requests);
        if (opened > 0)
            c.incoming_ = u32(opened);
        if (opened > 0) {
            const channel_create responses{channel_version, sizeof(channel_create), self.pid,
                                           child,           sizeof(response_frame), 0};
            opened = sdk::channel_open_extended(responses);
            if (opened > 0)
                c.outgoing_ = u32(opened);
        }
        if (opened <= 0) {
            c.close();
            return opened < 0 ? opened : process_error_state;
        }
        return 0;
    }
    i64 adopt() {
        using namespace xos;
        if (peer_ || incoming_ || outgoing_)
            return process_error_state;
        observe_native::snapshot self{};
        if (interactium::control_detail::observe(observe_native::query::process, 0, self) !=
                observe_native::result::ok ||
            !self.parent_pid)
            return process_error_denied;
        peer_ = owner_ = self.parent_pid;
        self_generation_ = self.image_generation;
        for (u32 index = 0; index < 128; ++index) {
            channel_info info{};
            const auto result = sdk::channel_get(index, info);
            if (result == thread_error_not_found)
                break;
            if (result) {
                close();
                return result;
            }
            if (info.peer_pid != peer_ || info.controller_pid != owner_)
                continue;
            if (info.version != channel_version || info.size != sizeof(info)) {
                close();
                return process_error_invalid;
            }
            if (info.rights == channel_receive && !incoming_)
                incoming_ = info.handle;
            else if (info.rights == channel_send && !outgoing_)
                outgoing_ = info.handle;
            else {
                close();
                return process_error_denied;
            }
        }
        observe_native::snapshot peer{};
        if (!interactium::control_detail::pair_matches(incoming_, outgoing_, peer_, owner_) ||
            interactium::control_detail::observe(observe_native::query::service, incoming_, peer, peer_) !=
                observe_native::result::ok) {
            close();
            return process_error_denied;
        }
        peer_generation_ = peer.image_generation;
        return 0;
    }
};
} // namespace mobius::session
