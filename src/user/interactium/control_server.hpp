// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#pragma once
#include <xos/interactium_control.hpp>
#include "admission.hpp"
#include "service.hpp"

namespace xos::interactium {
class control_server {
    struct controller {
        u64 pid = 0, generation = 0, issuer = 0, sequence = 0, deadline = 0;
        u32 incoming = 0, outgoing = 0;
        bool initialized = false, pending = false;
        control_wire::resource_response reply{};
    } owner_{}, launcher_{};
    admission_table& admission_;
    const service& manager_;
    u64 service_pid_ = 0, next_issuer_ = 2;
    bool open_ = false;

    static bool valid_header(const control_wire::request& request) {
        return request.version == control_wire::version && request.size == sizeof(request) &&
            !request.reserved && request.sequence != 0;
    }
    bool authenticated(const controller& context) const {
        if (!control_detail::pair_matches(context.incoming, context.outgoing, context.pid, owner_.pid)) return false;
        observe_native::snapshot peer{};
        return control_detail::observe(observe_native::query::service, context.incoming, peer, context.pid) == observe_native::result::ok &&
            peer.image_generation == context.generation;
    }
    void retire(controller& context) {
        admission_.revoke_issuer(context.issuer);
        if (context.incoming) (void)sdk::channel_close(context.incoming);
        if (context.outgoing) (void)sdk::channel_close(context.outgoing);
        context = {};
    }
    bool flush(controller& context, u64 now) {
        if (!context.pending) return true;
        if (now >= context.deadline) return false;
        const auto ready = sdk::channel_wait(context.outgoing, 0);
        if (ready == process_error_would_block) return true;
        if (ready != 0 ||
            sdk::ipc_send(context.outgoing, &context.reply, context.reply.header.size) != 0) return false;
        context.pending = false;
        return true;
    }
    bool queue_reply(controller& context, const control_wire::resource_response& value, u64 now) {
        if (context.pending || now >= ~u64{0} - control_wire::control_ns) return false;
        context.reply = value;
        context.pending = true;
        context.deadline = now + control_wire::control_ns;
        return flush(context, now);
    }
    bool reply(controller& context, u64 sequence, i64 result, u64 now) {
        control_wire::resource_response value{};
        value.header = {control_wire::version, sizeof(control_wire::response), sequence, result, 0};
        return queue_reply(context, value, now);
    }
    bool reply_resources(controller& context, const control_wire::request& request, u64 now) {
        using namespace control_wire;
        if (&context != &owner_) return reply(context, request.sequence, process_error_denied, now);
        if (request.flags || request.pid || request.image_generation || request.role != client_role::none ||
            request.incoming || request.outgoing) return reply(context, request.sequence, process_error_invalid, now);
        const i64 sampled_at = sdk::syscall(sys_clock_monotonic);
        if (sampled_at < 0) return reply(context, request.sequence, process_error_state, now);

        const auto grants = admission_.observe_resources();
        const auto resources = manager_.observe_resources();
        const u32 grant_capacity = grants.desktop_limit + grants.application_limit;
        const resource_response value{
            {version, sizeof(resource_response), request.sequence, 0, 0}, static_cast<u64>(sampled_at),
            {grants.desktop_grants + grants.application_grants, grant_capacity},
            {grants.attached_grants, grant_capacity},
            {resources.sessions.used, resources.sessions.limit},
            {resources.windows.used, resources.windows.limit},
            {resources.drawable_surfaces.used, resources.drawable_surfaces.limit},
            {resources.input_queue.used, resources.input_queue.limit}, 0,
        };
        return queue_reply(context, value, now);
    }
    i64 apply(controller& context, const control_wire::request& request, u64 now) {
        using namespace control_wire;
        if (!context.initialized) {
            if (request.action != operation::initialize || request.pid != context.pid ||
                request.image_generation != context.generation || request.flags ||
                request.role != client_role::none || request.incoming || request.outgoing) return process_error_denied;
            context.initialized = true;
            return 0;
        }
        if (request.action == operation::authorize) {
            if (request.incoming || request.outgoing || request.pid == context.pid || request.pid == service_pid_)
                return process_error_invalid;
            return admission_.authorize(context.issuer, request.pid, request.image_generation, request.role, request.flags);
        }
        if (request.flags || request.role != client_role::none) return process_error_invalid;
        if (request.action == operation::revoke) {
            if (request.incoming || request.outgoing) return process_error_invalid;
            return admission_.revoke(context.issuer, request.pid, request.image_generation);
        }
        if (context.issuer != 1) return process_error_denied;
        if (request.action == operation::attach_launcher) {
            if (launcher_.pid) return process_error_busy;
            if (!request.pid || !request.image_generation || request.pid == owner_.pid || request.pid == service_pid_ ||
                !next_issuer_ || now >= ~u64{0} - control_ns ||
                !control_detail::pair_matches(request.incoming, request.outgoing, request.pid, owner_.pid))
                return process_error_denied;
            launcher_.pid = request.pid; launcher_.generation = request.image_generation;
            launcher_.incoming = request.incoming; launcher_.outgoing = request.outgoing;
            launcher_.issuer = next_issuer_++; launcher_.deadline = now + control_ns;
            return 0;
        }
        if (request.action == operation::detach_launcher) {
            if (request.incoming || request.outgoing) return process_error_invalid;
            if (!launcher_.pid || launcher_.pid != request.pid || launcher_.generation != request.image_generation)
                return process_error_denied;
            retire(launcher_);
            return 0;
        }
        return process_error_invalid;
    }
    bool poll_one(controller& context, u64 now) {
        // A queued first packet does not extend the fixed initialization bound.
        if (!context.initialized && now >= context.deadline) return false;
        if (!control_detail::pair_matches(context.incoming, context.outgoing, context.pid, owner_.pid)) return false;
        const auto ready = sdk::channel_wait(context.incoming, 0);
        // An explicitly registered launcher is still building until its parent
        // returns from prepare_child. It must initialize within the fixed limit.
        if (!context.initialized && ready == process_error_would_block) return true;
        if (!authenticated(context) || !flush(context, now)) return false;
        if (context.pending || ready == process_error_would_block) return true;
        if (ready != 0) return false;
        control_wire::request request{};
        if (sdk::ipc_recv(context.incoming, &request, sizeof(request)) != static_cast<i64>(sizeof(request)) ||
            !valid_header(request) || context.sequence == ~u64{0} || request.sequence != context.sequence + 1) return false;
        // Recheck after consumption; a preserved channel from a replacement
        // image cannot continue the old controller's authorization sequence.
        if (!authenticated(context)) return false;
        const bool was_initialized = context.initialized;
        if (was_initialized && request.action == control_wire::operation::resource_snapshot) {
            context.sequence = request.sequence;
            return reply_resources(context, request, now);
        }
        const auto result = apply(context, request, now);
        if (!was_initialized && result != 0) return false;
        context.sequence = request.sequence;
        return reply(context, request.sequence, result, now);
    }
public:
    control_server(admission_table& admission, const service& manager)
        : admission_(admission), manager_(manager) {}
    ~control_server() { close(); }
    bool open() {
        if (open_) return false;
        observe_native::snapshot self{};
        if (control_detail::observe(observe_native::query::process, 0, self) != observe_native::result::ok || !self.parent_pid)
            return false;
        service_pid_ = self.pid; owner_.pid = self.parent_pid; owner_.issuer = 1;
        for (u32 index = 0; index < 128; ++index) {
            channel_info info{};
            const auto result = sdk::channel_get(index, info);
            if (result == thread_error_not_found) break;
            if (result != 0 || info.version != channel_version || info.size != sizeof(info)) return false;
            if (info.peer_pid != owner_.pid || info.controller_pid != owner_.pid) continue;
            if (info.rights == channel_receive && !owner_.incoming) owner_.incoming = info.handle;
            else if (info.rights == channel_send && !owner_.outgoing) owner_.outgoing = info.handle;
            else return false;
        }
        if (!control_detail::pair_matches(owner_.incoming, owner_.outgoing, owner_.pid, owner_.pid)) return false;
        u64 until = 0;
        if (!control_detail::deadline(until)) return false;
        control_wire::request request{};
        if (sdk::channel_receive_wait(owner_.incoming, &request, sizeof(request), until) != static_cast<i64>(sizeof(request)) ||
            !valid_header(request) || request.sequence != 1 || request.action != control_wire::operation::initialize ||
            request.pid != owner_.pid || !request.image_generation || request.flags || request.incoming || request.outgoing ||
            request.role != control_wire::client_role::none) return false;
        owner_.generation = request.image_generation;
        if (!authenticated(owner_)) return false;
        owner_.sequence = 1; owner_.initialized = true;
        open_ = true;
        return true;
    }
    bool ready(u64 now) { return open_ && reply(owner_, 1, 0, now); }
    // Always poll control before named accepts, protocol steps or hardware input.
    bool poll(u64 now) {
        if (!open_ || !poll_one(owner_, now)) { close(); return false; }
        if (launcher_.pid && !poll_one(launcher_, now)) retire(launcher_);
        return true;
    }
    void close() {
        retire(launcher_);
        retire(owner_);
        admission_.clear();
        open_ = false;
    }
};
}
