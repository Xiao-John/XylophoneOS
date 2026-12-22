// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#pragma once
#include <xos/channel_io.hpp>
#include <xos/interactium_control_abi.hpp>

namespace xos::interactium {
namespace control_detail {
inline bool deadline(u64& result) {
    const i64 now = sdk::syscall(sys_clock_monotonic);
    if (now < 0 || static_cast<u64>(now) >= ~u64{0} - control_wire::control_ns) return false;
    result = static_cast<u64>(now) + control_wire::control_ns;
    return true;
}
inline observe_native::result observe(observe_native::query kind, u64 target,
                                       observe_native::snapshot& result, u64 expected = 0) {
    u64 until = 0;
    if (!deadline(until)) return observe_native::result::deadline;
    const observe_native::request request{observe_native::version, sizeof(observe_native::request),
        kind, 0, target, expected, 0, until};
    return sdk::observe(request, result);
}
inline bool pair_matches(u32 incoming, u32 outgoing, u64 peer, u64 owner) {
    bool in = false, out = false;
    for (u32 index = 0; index < 128; ++index) {
        channel_info info{};
        const auto result = sdk::channel_get(index, info);
        if (result == thread_error_not_found) break;
        if (result != 0 || info.version != channel_version || info.size != sizeof(info)) return false;
        if (info.handle != incoming && info.handle != outgoing) continue;
        if (info.peer_pid != peer || info.controller_pid != owner) return false;
        if (info.handle == incoming && info.rights == channel_receive && !in) in = true;
        else if (info.handle == outgoing && info.rights == channel_send && !out) out = true;
        else return false;
    }
    return incoming && outgoing && incoming != outgoing && in && out;
}
}

// Possession of this C++ value is not authority: each operation uses sys81
// channels authenticated by the kernel. Only a trusted non-GUI launcher gets
// these channels; a window-protocol client cannot authorize itself or another PID.
class desktop_controller {
    u64 service_ = 0, service_generation_ = 0, owner_ = 0, self_generation_ = 0, sequence_ = 1;
    u32 incoming_ = 0, outgoing_ = 0;
    bool ready_ = false;
    struct issued { u64 pid = 0, generation = 0; } issued_[control_wire::admission_capacity]{};
    u32 launcher_incoming_ = 0, launcher_outgoing_ = 0;
    u64 launcher_pid_ = 0, launcher_generation_ = 0;

    static bool matches(const control_wire::response& reply, u64 sequence, u32 size) {
        return reply.version == control_wire::version && reply.size == size &&
            reply.sequence == sequence && !reply.reserved;
    }
    i64 receive(u64 sequence, u64 until) {
        control_wire::response reply{};
        const i64 result = sdk::channel_receive_wait(incoming_, &reply, sizeof(reply), until);
        if (result != static_cast<i64>(sizeof(reply)) || !matches(reply, sequence, sizeof(reply))) {
            close();
            return result < 0 ? result : process_error_invalid;
        }
        return reply.result;
    }
    i64 send_request(control_wire::request& request, u64& until, i64 unavailable = process_error_denied) {
        if (!live() || sequence_ == ~u64{0}) return unavailable;
        if (!control_detail::deadline(until)) return process_error_state;
        request.version = control_wire::version;
        request.size = sizeof(request);
        request.sequence = sequence_++;
        const auto result = sdk::channel_send_wait(outgoing_, &request, sizeof(request), until);
        if (result != 0) close();
        return result;
    }
    i64 exchange(control_wire::request request) {
        u64 until = 0;
        const i64 result = send_request(request, until);
        return result == 0 ? receive(request.sequence, until) : result;
    }
    bool prune() {
        for (auto& item : issued_) {
            if (!item.pid) continue;
            observe_native::snapshot snapshot{};
            const auto observed = control_detail::observe(observe_native::query::process, item.pid, snapshot);
            if (observed == observe_native::result::ok &&
                snapshot.image_generation == item.generation &&
                snapshot.process_state != observe_native::state::dead && !(snapshot.flags & observe_native::flag_closing)) continue;
            if (observed != observe_native::result::ok && observed != observe_native::result::denied) return false;
            control_wire::request request{};
            request.action = control_wire::operation::revoke;
            request.pid = item.pid; request.image_generation = item.generation;
            const auto result = exchange(request);
            if (result != 0 && result != process_error_denied) return false;
            item = {};
        }
        return true;
    }
    i64 create_pair(u64 sender, u64 receiver, u32& handle, u32 capacity = sizeof(control_wire::request)) {
        const channel_create request{channel_version, sizeof(channel_create), sender, receiver, capacity, 0};
        const auto result = sdk::channel_open_extended(request);
        if (result <= 0) return result < 0 ? result : process_error_state;
        handle = static_cast<u32>(result);
        return 0;
    }
public:
    desktop_controller() = default;
    desktop_controller(const desktop_controller&) = delete;
    desktop_controller& operator=(const desktop_controller&) = delete;
    ~desktop_controller() { close(); }
    u64 service_pid() const { return service_; }
    void close() {
        if (outgoing_) (void)sdk::channel_close(outgoing_);
        if (incoming_) (void)sdk::channel_close(incoming_);
        if (launcher_incoming_) (void)sdk::channel_close(launcher_incoming_);
        if (launcher_outgoing_) (void)sdk::channel_close(launcher_outgoing_);
        service_ = service_generation_ = owner_ = self_generation_ = 0;
        incoming_ = outgoing_ = launcher_incoming_ = launcher_outgoing_ = 0;
        launcher_pid_ = launcher_generation_ = 0;
        ready_ = false; sequence_ = 1;
        for (auto& item : issued_) item = {};
    }
    bool live() const {
        if (!ready_ || !control_detail::pair_matches(incoming_, outgoing_, service_, owner_)) return false;
        observe_native::snapshot peer{}, self{};
        return control_detail::observe(observe_native::query::service, incoming_, peer, service_) == observe_native::result::ok &&
            peer.image_generation == service_generation_ &&
            control_detail::observe(observe_native::query::process, 0, self) == observe_native::result::ok &&
            self.image_generation == self_generation_;
    }
    // Called by the loader with its owned building child, before first runnable.
    static i64 prepare_service(u64 child, void* context) {
        auto& self = *static_cast<desktop_controller*>(context);
        if (!child || self.service_ || self.incoming_ || self.outgoing_) return process_error_state;
        observe_native::snapshot owner{}, target{};
        if (control_detail::observe(observe_native::query::process, 0, owner) != observe_native::result::ok ||
            control_detail::observe(observe_native::query::process, child, target) != observe_native::result::ok ||
            target.parent_pid != owner.pid || target.process_state != observe_native::state::building) return process_error_denied;
        self.owner_ = owner.pid; self.self_generation_ = owner.image_generation;
        self.service_ = child; self.service_generation_ = target.image_generation;
        i64 result = self.create_pair(owner.pid, child, self.outgoing_);
        if (!result) result = self.create_pair(child, owner.pid, self.incoming_,
                                             sizeof(control_wire::resource_response));
        // A building process cannot receive IPC. Only the endpoint identities
        // are prepared here; await_service initializes after the child starts.
        if (result) self.close();
        else self.sequence_ = 2;
        return result;
    }
    i64 await_service(i64 child) {
        if (child <= 0 || static_cast<u64>(child) != service_ || ready_) {
            close(); return child < 0 ? child : process_error_state;
        }
        u64 until = 0;
        if (!control_detail::deadline(until)) { close(); return process_error_state; }
        const control_wire::request request{control_wire::version, sizeof(control_wire::request),
            control_wire::operation::initialize, 0, 1, owner_, self_generation_,
            control_wire::client_role::none, 0, 0, 0};
        const auto sent = sdk::channel_send_wait(outgoing_, &request, sizeof(request), until);
        if (sent != 0) { close(); return sent; }
        const auto result = receive(1, until);
        if (result != 0) { close(); return result; }
        ready_ = true;
        if (!live()) { close(); return process_error_denied; }
        return 0;
    }
    // A separately granted, non-GUI session launcher adopts only a unique pair
    // whose controller is its kernel-authenticated parent, never an argv PID.
    i64 adopt_launcher() {
        if (service_ || incoming_ || outgoing_) return process_error_state;
        observe_native::snapshot self{};
        if (control_detail::observe(observe_native::query::process, 0, self) != observe_native::result::ok || !self.parent_pid)
            return process_error_denied;
        for (u32 index = 0; index < 128; ++index) {
            channel_info info{};
            const auto result = sdk::channel_get(index, info);
            if (result == thread_error_not_found) break;
            if (result != 0) { close(); return result; }
            if (info.controller_pid != self.parent_pid || info.peer_pid == self.parent_pid) continue;
            if (info.version != channel_version || info.size != sizeof(info) ||
                (service_ && service_ != info.peer_pid)) { close(); return process_error_denied; }
            service_ = info.peer_pid;
            if (info.rights == channel_receive && !incoming_) incoming_ = info.handle;
            else if (info.rights == channel_send && !outgoing_) outgoing_ = info.handle;
            else { close(); return process_error_denied; }
        }
        owner_ = self.parent_pid; self_generation_ = self.image_generation;
        observe_native::snapshot peer{};
        if (!control_detail::pair_matches(incoming_, outgoing_, service_, owner_) ||
            control_detail::observe(observe_native::query::service, incoming_, peer, service_) != observe_native::result::ok) {
            close(); return process_error_denied;
        }
        service_generation_ = peer.image_generation; ready_ = true;
        control_wire::request request{};
        request.action = control_wire::operation::initialize;
        request.pid = self.pid; request.image_generation = self.image_generation;
        const auto result = exchange(request);
        if (result) close();
        return result;
    }
    i64 query_resources(control_wire::resource_response& output) {
        if (!owner_) return process_error_state;
        if (owner_ != sdk::pid()) return process_error_denied;
        control_wire::request request{};
        request.action = control_wire::operation::resource_snapshot;
        u64 until = 0;
        const auto sent = send_request(request, until, process_error_state);
        if (sent != 0) return sent;
        control_wire::resource_response snapshot{};
        const auto received = sdk::channel_receive_wait(incoming_, &snapshot, sizeof(snapshot), until);
        if (received < 0) { close(); return received; }
        if (!live()) { close(); return process_error_denied; }
        const i64 now = sdk::syscall(sys_clock_monotonic);
        if (now < 0) { close(); return process_error_state; }
        if (static_cast<u64>(now) >= until) { close(); return thread_error_timeout; }
        if (received == sizeof(control_wire::response) &&
            matches(snapshot.header, request.sequence, sizeof(control_wire::response)) &&
            snapshot.header.result < 0) return snapshot.header.result;

        const auto valid = [](control_wire::resource_count count) { return count.used <= count.capacity; };
        if (received != sizeof(snapshot) || !matches(snapshot.header, request.sequence, sizeof(snapshot)) ||
            snapshot.header.result || snapshot.reserved || snapshot.sampled_at_ns > static_cast<u64>(now) ||
            !valid(snapshot.grants) || !valid(snapshot.attached_grants) || !valid(snapshot.sessions) ||
            !valid(snapshot.windows) || !valid(snapshot.drawables) || !valid(snapshot.pending_inputs) ||
            snapshot.attached_grants.capacity != snapshot.grants.capacity ||
            snapshot.attached_grants.used > snapshot.grants.used) {
            close();
            return process_error_invalid;
        }
        output = snapshot;
        return 0;
    }
    i64 authorize(u64 child, control_wire::client_role role, u64& generation) {
        generation = 0;
        if (!live() || !prune()) return process_error_denied;
        issued* available = nullptr;
        for (auto& item : issued_) if (!item.pid && !available) available = &item;
        if (!available) return process_error_resources;
        observe_native::snapshot target{};
        if (control_detail::observe(observe_native::query::process, child, target) != observe_native::result::ok ||
            target.parent_pid != sdk::pid() || target.process_state != observe_native::state::building) return process_error_denied;
        control_wire::request request{};
        request.action = control_wire::operation::authorize;
        request.flags = control_wire::launch_activation;
        request.pid = child; request.image_generation = target.image_generation; request.role = role;
        const auto result = exchange(request);
        if (!result) { *available = {child, target.image_generation}; generation = target.image_generation; }
        return result;
    }
    i64 revoke(u64 child, u64 generation) {
        control_wire::request request{};
        request.action = control_wire::operation::revoke;
        request.pid = child; request.image_generation = generation;
        const auto result = exchange(request);
        if (result == 0 || result == process_error_denied)
            for (auto& item : issued_) if (item.pid == child && item.generation == generation) item = {};
        return result;
    }
    i64 attach_launcher(u64 child, u64& generation) {
        generation = 0;
        // Only the original service owner may delegate a launcher. A delegated
        // launcher never gets a path to propagate its control rights further.
        if (!live() || owner_ != sdk::pid()) return process_error_denied;
        if (launcher_pid_) {
            observe_native::snapshot old{};
            const auto status = control_detail::observe(observe_native::query::process, launcher_pid_, old);
            if (status == observe_native::result::ok && old.image_generation == launcher_generation_ &&
                old.process_state != observe_native::state::dead && !(old.flags & observe_native::flag_closing)) return process_error_busy;
            if (status != observe_native::result::ok && status != observe_native::result::denied) return process_error_state;
            (void)detach_launcher();
        }
        observe_native::snapshot target{};
        if (control_detail::observe(observe_native::query::process, child, target) != observe_native::result::ok ||
            target.parent_pid != owner_ || target.process_state != observe_native::state::building) return process_error_denied;
        launcher_pid_ = child; launcher_generation_ = target.image_generation;
        i64 result = create_pair(child, service_, launcher_incoming_);
        if (!result) result = create_pair(service_, child, launcher_outgoing_);
        if (!result) {
            control_wire::request request{};
            request.action = control_wire::operation::attach_launcher;
            request.pid = child; request.image_generation = target.image_generation;
            request.incoming = launcher_incoming_; request.outgoing = launcher_outgoing_;
            result = exchange(request);
        }
        if (result) (void)detach_launcher();
        else generation = target.image_generation;
        return result;
    }
    i64 detach_launcher() {
        i64 result = 0;
        if (launcher_pid_ && live()) {
            control_wire::request request{};
            request.action = control_wire::operation::detach_launcher;
            request.pid = launcher_pid_; request.image_generation = launcher_generation_;
            result = exchange(request);
        }
        if (launcher_incoming_) (void)sdk::channel_close(launcher_incoming_);
        if (launcher_outgoing_) (void)sdk::channel_close(launcher_outgoing_);
        launcher_incoming_ = launcher_outgoing_ = 0;
        launcher_pid_ = launcher_generation_ = 0;
        return result;
    }
};

struct desktop_launch {
    desktop_controller& controller;
    control_wire::client_role role = control_wire::client_role::application;
    bool launcher = false;
    i64 (*prior_prepare)(u64, void*) = nullptr;
    void* prior_context = nullptr;
    u64 pid = 0, generation = 0;
    static i64 prepare(u64 child, void* context) {
        auto& self = *static_cast<desktop_launch*>(context);
        if (self.prior_prepare) {
            const auto result = self.prior_prepare(child, self.prior_context);
            if (result) return result;
        }
        const auto result = self.launcher ? self.controller.attach_launcher(child, self.generation)
                                         : self.controller.authorize(child, self.role, self.generation);
        if (!result) self.pid = child;
        return result;
    }
    void install(sdk::spawn_options& options) {
        // The dynamic readiness pair composes with the explicit desktop pair;
        // use the existing six-endpoint owner budget, without terminal metadata.
        options.extended_control_channels = true;
        prior_prepare = options.prepare_child; prior_context = options.prepare_context;
        options.prepare_child = prepare; options.prepare_context = this;
    }
    void finish(i64 result) {
        if (result > 0 || !pid) return;
        if (launcher) (void)controller.detach_launcher();
        else (void)controller.revoke(pid, generation);
        pid = generation = 0;
    }
};
}
