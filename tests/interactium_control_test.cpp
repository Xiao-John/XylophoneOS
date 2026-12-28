// SPDX-License-Identifier: LicenseRef-MITNC-1.0
// Production controller/server over a host model of the existing sys81/sys90
// ownership rules. This is not a kernel or guest execution claim.
#include <cassert>
#include <cstdio>
#include <cstring>
#include <vector>
#include <xos/launch_control.hpp>
#include "../src/user/interactium/control_server.hpp"

using namespace xos;
using namespace xos::interactium;
namespace model {
struct process { u64 pid, parent, generation; bool building = false, alive = true; };
struct channel { u32 handle; u64 owner, sender, receiver; u32 capacity; bool alive = true; std::vector<u8> data; };
std::vector<process> processes;
std::vector<channel> channels;
u64 caller = 17, now = 100;
u64 entropy = 1000;
u32 next_handle = 100, fail_create = 0, create_calls = 0, building_sends = 0;
control_server* server = nullptr;
bool server_started = false;
bool legacy_resources = false, corrupt_resources = false, replace_service_after_snapshot = false;
bool delay_resource_reply = false;
constexpr u64 service_pid = 70;
process* task(u64 pid) { for (auto& p : processes) if (p.pid == pid && p.alive) return &p; return nullptr; }
channel* endpoint(u64 handle) { for (auto& c : channels) if (c.handle == handle && c.alive) return &c; return nullptr; }
void add(u64 pid, u64 parent, bool building = true, u64 generation = 1) {
    processes.push_back({pid, parent, generation, building, true});
}
void reset() { processes.clear(); channels.clear(); caller = 17; now = 100; next_handle = 100;
    fail_create = create_calls = building_sends = 0; server = nullptr; server_started = false;
    legacy_resources = corrupt_resources = replace_service_after_snapshot = delay_resource_reply = false;
    add(17, 7, false); add(service_pid, 17); }
bool controlled(process* p) { return p && (p->pid == caller || p->parent == caller); }
bool ready(const channel& c) { return c.sender == caller ? c.data.empty() : c.receiver == caller && !c.data.empty(); }
u32 count() { u32 n = 0; for (const auto& c : channels) n += c.alive; return n; }
void pump() {
    if (!server || caller == service_pid) return;
    const u64 previous = caller; caller = service_pid;
    if (!server_started) server_started = server->open() && server->ready(now);
    else (void)server->poll(now);
    caller = previous;
}
}

namespace xos::sdk {
i64 syscall(u64 number, u64 a, u64 b, u64 c) {
    using namespace model;
    if (number == 6) return static_cast<i64>(caller);
    if (number == sys_clock_monotonic) return static_cast<i64>(now);
    if (number == sys_random_bytes) { assert(b == sizeof(u64)); *reinterpret_cast<u64*>(a) = ++entropy; return 0; }
    if (number == sys_observe) {
        const auto& request = *reinterpret_cast<const observe_native::request*>(a);
        auto& out = *reinterpret_cast<observe_native::snapshot*>(b);
        assert(request.version == observe_native::version && request.size == sizeof(request));
        if (request.deadline_ns <= now) return static_cast<i64>(observe_native::result::deadline);
        process* target = nullptr;
        if (request.kind == observe_native::query::process) {
            target = task(request.target ? request.target : caller);
            if (!controlled(target)) return static_cast<i64>(observe_native::result::denied);
        } else {
            auto* ep = endpoint(request.target);
            if (!ep || (ep->sender != caller && ep->receiver != caller)) return static_cast<i64>(observe_native::result::denied);
            target = task(ep->sender == caller ? ep->receiver : ep->sender);
            if (!target || target->building) return static_cast<i64>(observe_native::result::unavailable);
        }
        if ((request.expected_pid && request.expected_pid != target->pid) ||
            (request.expected_generation && request.expected_generation != target->generation))
            return static_cast<i64>(observe_native::result::stale);
        out = {}; out.version = observe_native::version; out.size = sizeof(out); out.kind = request.kind;
        out.pid = target->pid; out.parent_pid = target->parent; out.image_generation = target->generation;
        out.process_state = target->building ? observe_native::state::building : observe_native::state::ready;
        out.observed_at_ns = out.completed_at_ns = now;
        return 0;
    }
    if (number == sys_channel) {
        const auto action = static_cast<channel_action>(a);
        if (action == channel_action::create || action == channel_action::create_extended) {
            const auto& request = *reinterpret_cast<const channel_create*>(b);
            assert(request.version == channel_version && request.size == sizeof(request));
            if (!controlled(task(request.sender_pid)) || !controlled(task(request.receiver_pid))) return process_error_denied;
            if (fail_create && ++create_calls == fail_create) return process_error_resources;
            u32 owned = 0;
            for (const auto& item : channels) owned += item.alive && item.owner == caller;
            if (owned >= (action == channel_action::create_extended ? 6u : 4u)) return process_error_resources;
            const auto handle = next_handle++;
            channels.push_back({handle, caller, request.sender_pid, request.receiver_pid, request.capacity, true, {}});
            return handle;
        }
        if (action == channel_action::enumerate) {
            u32 index = 0;
            for (const auto& item : channels) {
                if (!item.alive || (item.sender != caller && item.receiver != caller)) continue;
                if (index++ != b) continue;
                const bool sender = item.sender == caller;
                *reinterpret_cast<channel_info*>(c) = {channel_version, sizeof(channel_info), item.handle,
                    sender ? channel_send : channel_receive, sender ? item.receiver : item.sender, item.owner};
                return 0;
            }
            return thread_error_not_found;
        }
        auto* ep = endpoint(b);
        if (!ep || (ep->owner != caller && ep->sender != caller && ep->receiver != caller)) return process_error_denied;
        if (action == channel_action::close) { ep->alive = false; ep->data.clear(); return 0; }
        if (action == channel_action::wait) {
            if (ep->sender != caller && ep->receiver != caller) return process_error_denied;
            if (ready(*ep)) return 0;
            if (c == 0) return process_error_would_block;
            if (c > now) pump();
            ep = endpoint(b);
            if (!ep) return process_error_denied;
            if (ready(*ep)) return 0;
            if (c > now) now = c;
            return thread_error_timeout;
        }
        return process_error_invalid;
    }
    if (number == 4 || number == 5) {
        auto* ep = endpoint(a);
        if (!ep || (number == 4 ? ep->sender != caller : ep->receiver != caller)) return process_error_denied;
        if (number == 4) {
            auto* receiver = task(ep->receiver);
            if (!receiver || receiver->building) {
                if (receiver && receiver->building) ++building_sends;
                return pipe_error_broken;
            }
            if (!ep->data.empty()) return ipc_error_full;
            if (c > ep->capacity) return process_error_invalid;
            const auto* data = reinterpret_cast<const u8*>(b);
            ep->data.assign(data, data + c);
            if (legacy_resources && ep->receiver == service_pid && c == sizeof(control_wire::request)) {
                control_wire::request wire{};
                std::memcpy(&wire, ep->data.data(), sizeof(wire));
                if (wire.action == control_wire::operation::resource_snapshot) {
                    wire.action = static_cast<control_wire::operation>(0xFFFFFFFFu);
                    std::memcpy(ep->data.data(), &wire, sizeof(wire));
                }
            }
            if (corrupt_resources && ep->sender == service_pid && c == sizeof(control_wire::resource_response)) {
                control_wire::resource_response wire{};
                std::memcpy(&wire, ep->data.data(), sizeof(wire));
                wire.windows.used = wire.windows.capacity + 1;
                std::memcpy(ep->data.data(), &wire, sizeof(wire));
            }
            return 0;
        }
        if (ep->data.empty()) return ipc_error_empty;
        if (c < ep->data.size()) return process_error_invalid;
        const auto size = ep->data.size(); std::memcpy(reinterpret_cast<void*>(b), ep->data.data(), size);
        ep->data.clear();
        if (ep->sender == service_pid && size == sizeof(control_wire::resource_response)) {
            if (replace_service_after_snapshot) ++task(service_pid)->generation;
            if (delay_resource_reply) now += control_wire::control_ns;
        }
        return static_cast<i64>(size);
    }
    return process_error_invalid;
}
}

static surface_pool surfaces;

struct world {
    admission_table permissions;
    service manager{surfaces};
    desktop_controller owner;
    control_server server{permissions, manager};
    explicit world(bool legacy_channel = false) {
        model::reset();
        assert(desktop_controller::prepare_service(70, &owner) == 0);
        if (legacy_channel) model::channels[1].capacity = sizeof(control_wire::request);
        assert(model::building_sends == 0);
        for (const auto& channel : model::channels) assert(channel.data.empty());
        model::task(70)->building = false;
        model::server = &server; model::caller = 17;
        assert(owner.await_service(70) == 0 && owner.live());
    }
    ~world() { model::caller = 17; owner.close(); model::caller = 70; server.close(); model::server = nullptr; }
};
static void mark(const char* name) { std::printf("PASS %s\n", name); }

int main() {
    {
        model::reset(); desktop_controller controller;
        model::fail_create = 2;
        assert(desktop_controller::prepare_service(70, &controller) == process_error_resources);
        assert(model::count() == 0 && controller.service_pid() == 0);
        model::fail_create = 0; model::task(70)->building = false;
        assert(desktop_controller::prepare_service(70, &controller) == process_error_denied && model::count() == 0);
        mark("bootstrap_callback_before_runnable_and_partial_pair_rollback");
    }
    {
        world state; model::add(41, 17); model::add(99, 900);
        u64 generation = 0;
        assert(state.owner.authorize(99, control_wire::client_role::application, generation) == process_error_denied);
        assert(state.owner.authorize(41, control_wire::client_role::application, generation) == 0 && generation == 1);
        auto ticket = state.permissions.attach(41, 1); assert(ticket && ticket.activate); state.permissions.release(ticket);
        assert(!state.permissions.attach(99, 1));
        model::task(41)->building = false;
        assert(state.owner.authorize(41, control_wire::client_role::application, generation) == process_error_denied);
        model::add(1000, 17, false); model::caller = 1000;
        const auto& control = model::channels[0];
        control_wire::request forged{};
        assert(sdk::ipc_send(control.handle, &forged, sizeof(forged)) == process_error_denied);
        desktop_controller gui;
        assert(gui.adopt_launcher() == process_error_denied);
        mark("explicit_child_admission_and_ordinary_gui_cannot_use_control");
    }
    {
        world state; model::add(41, 17);
        desktop_launch launch{state.owner}; sdk::spawn_options options{}; launch.install(options);
        assert(options.prepare_child(41, options.prepare_context) == 0);
        launch.finish(process_error_resources);
        assert(!state.permissions.attach(41, 1));
        model::add(42, 17); u64 generation = 0;
        assert(state.owner.authorize(42, control_wire::client_role::desktop, generation) == 0);
        assert(!state.permissions.attach(42, 2));
        model::task(42)->generation = 2; model::task(42)->building = false;
        model::add(43, 17);
        assert(state.owner.authorize(43, control_wire::client_role::desktop, generation) == 0);
        assert(!state.permissions.attach(42, 1) && state.permissions.attach(43, 1));
        mark("launch_abort_rolls_back_and_exec_generation_retires_old_grant");
    }
    {
        world state; model::add(100, 17); u64 generation = 0;
        assert(state.owner.attach_launcher(100, generation) == 0 && model::count() == 4);
        model::task(100)->building = false; model::caller = 100;
        desktop_controller launcher; assert(launcher.adopt_launcher() == 0 && launcher.live());
        model::add(101, 100); model::add(102, 100);
        assert(launcher.authorize(101, control_wire::client_role::desktop, generation) == 0);
        assert(launcher.attach_launcher(102, generation) == process_error_denied);
        control_wire::resource_response denied{};
        denied.sampled_at_ns = 77;
        assert(launcher.query_resources(denied) == process_error_denied && denied.sampled_at_ns == 77);

        // Submit through the real channel to exercise the server-side gate.
        const control_wire::request query{control_wire::version, sizeof(control_wire::request),
            control_wire::operation::resource_snapshot, 0, 3, 0, 0, control_wire::client_role::none, 0, 0, 0};
        assert(sdk::ipc_send(model::channels[2].handle, &query, sizeof(query)) == 0);
        control_wire::response rejection{};
        assert(sdk::channel_receive_wait(model::channels[3].handle, &rejection, sizeof(rejection),
                                         model::now + control_wire::control_ns) == sizeof(rejection));
        assert(rejection.sequence == 3 && rejection.size == sizeof(rejection) &&
               rejection.result == process_error_denied);
        const auto ticket = state.permissions.attach(101, 1); assert(ticket);
        launcher.close(); model::caller = 70;
        assert(state.server.poll(model::now) && !state.permissions.valid(ticket));
        model::caller = 17; assert(state.owner.live());
        model::task(100)->alive = false;
        model::add(110, 17);
        assert(state.owner.attach_launcher(110, generation) == 0);
        model::task(110)->building = false; model::caller = 110;
        desktop_controller relogin; assert(relogin.adopt_launcher() == 0);
        model::add(111, 110);
        assert(relogin.authorize(111, control_wire::client_role::desktop, generation) == 0);
        assert(!state.permissions.valid(ticket) && state.permissions.attach(111, 1));
        relogin.close();
        mark("trusted_launcher_chain_child_gui_isolation_close_and_relogin");
    }
    {
        world state; model::add(41, 17); u64 generation = 0;
        assert(state.owner.authorize(41, control_wire::client_role::desktop, generation) == 0);
        const auto old = state.permissions.attach(41, 1); assert(old);
        // Even deliberately preserved sys81 endpoints do not carry authority
        // into the controller's new image.
        ++model::task(17)->generation; model::caller = 70;
        assert(!state.server.poll(model::now) && !state.permissions.valid(old));
        assert(model::count() == 0);
        mark("controller_exec_invalidates_preserved_channels_and_all_admissions");
    }
    {
        model::reset(); desktop_controller owner;
        assert(desktop_controller::prepare_service(70, &owner) == 0);
        model::task(70)->building = false;
        const control_wire::request request{control_wire::version, sizeof(control_wire::request),
            control_wire::operation::initialize, 0, 1, 17, 999, control_wire::client_role::none, 0, 0, 0};
        assert(sdk::ipc_send(model::channels[0].handle, &request, sizeof(request)) == 0);
        model::caller = 70;
        admission_table permissions; service manager; control_server server(permissions, manager);
        assert(!server.open()); server.close();
        assert(model::count() == 0);
        mark("forged_bootstrap_generation_fails_closed");
    }
    {
        world state; model::add(100, 17); u64 generation = 0;
        assert(state.owner.attach_launcher(100, generation) == 0);
        model::caller = 70;
        assert(state.server.poll(model::now) && model::count() == 4);
        model::now += control_wire::control_ns;
        assert(state.server.poll(model::now) && model::count() == 2);
        model::caller = 17; assert(state.owner.live());
        mark("uninitialized_launcher_deadline_retires_only_delegated_control");
    }
    {
        world state; model::add(41, 17); u64 generation = 0;
        assert(state.owner.authorize(41, control_wire::client_role::application, generation) == 0);
        const auto ticket = state.permissions.attach(41, 1); assert(ticket);
        const control_wire::request replay{control_wire::version, sizeof(control_wire::request),
            control_wire::operation::authorize, control_wire::launch_activation, 2, 42, 1,
            control_wire::client_role::application, 0, 0, 0};
        assert(sdk::ipc_send(model::channels[0].handle, &replay, sizeof(replay)) == 0);
        model::caller = 70;
        assert(!state.server.poll(model::now) && !state.permissions.valid(ticket) && model::count() == 0);
        mark("replayed_control_sequence_closes_authority_and_windows");
    }
    {
        world state;
        control_wire::request request{control_wire::version, sizeof(control_wire::request),
            control_wire::operation::authorize, control_wire::launch_activation, 2, 41, 1,
            control_wire::client_role::application, 0, 0, 0};
        const u32 outgoing = model::channels[0].handle;
        assert(sdk::ipc_send(outgoing, &request, sizeof(request)) == 0);
        model::caller = 70; assert(state.server.poll(model::now));
        const auto ticket = state.permissions.attach(41, 1); assert(ticket);
        // Leave the first reply full, then force the next bounded reply to wait.
        model::caller = 17; ++request.sequence; request.pid = 42;
        assert(sdk::ipc_send(outgoing, &request, sizeof(request)) == 0);
        model::caller = 70; assert(state.server.poll(model::now));
        model::now += control_wire::control_ns;
        assert(!state.server.poll(model::now) && !state.permissions.valid(ticket) && model::count() == 0);
        mark("control_reply_backpressure_deadline_revokes_all_grants");
    }
    {
        world state; model::caller = 70;
        for (unsigned step = 0; step < 10; ++step) {
            model::now += 10000000;
            assert(state.server.poll(model::now) && model::count() == 2);
        }
        model::caller = 17; assert(state.owner.live());
        mark("empty_nonblocking_control_polls_preserve_live_session");
    }
    {
        world state; model::add(100, 17);
        desktop_launch launcher{state.owner}; launcher.launcher = true;
        sdk::spawn_options options{}; launcher.install(options);
        assert(options.extended_control_channels && options.terminal_send_handle == nullptr);
        assert(options.prepare_child(100, options.prepare_context) == 0 && model::count() == 4);
        // This is the real runtime launch controller, after the real desktop
        // callback, matching load.cpp's callback order before first runnable.
        launch::descriptor ready{};
        assert(launch::record_child(100, model::now + control_wire::control_ns, ready,
                                   {}, nullptr, nullptr, false) == process_error_resources);
        assert(model::count() == 4);
        assert(launch::record_child(100, model::now + control_wire::control_ns, ready,
                                   {}, nullptr, nullptr, options.extended_control_channels) == 0);
        assert(model::count() == 6 && model::building_sends == 0);
        const channel_create excess{channel_version, sizeof(channel_create), 17, 100, 8, 0};
        assert(sdk::channel_open_extended(excess) == process_error_resources);
        assert(launch::close_control(100) == 0 && model::count() == 4);
        launcher.finish(process_error_resources);
        assert(model::count() == 2 && state.owner.live());
        mark("desktop_callback_then_real_dynamic_controls_four_to_six_and_rollback");
    }
    {
        world state; model::add(100, 17); u64 generation = 0;
        assert(state.owner.attach_launcher(100, generation) == 0);
        model::task(100)->building = false; model::caller = 100;
        model::now += control_wire::control_ns;
        const control_wire::request late{control_wire::version, sizeof(control_wire::request),
            control_wire::operation::initialize, 0, 1, 100, 1, control_wire::client_role::none, 0, 0, 0};
        assert(sdk::ipc_send(model::channels[2].handle, &late, sizeof(late)) == 0);
        model::caller = 70;
        assert(state.server.poll(model::now) && model::count() == 2);
        model::caller = 17; assert(state.owner.live());
        mark("queued_first_initialize_at_deadline_cannot_extend_control_lifetime");
    }
    {
        world state;
        assert(model::channels[0].capacity == sizeof(control_wire::request));
        assert(model::channels[1].capacity == sizeof(control_wire::resource_response));
        control_wire::resource_response reply{};
        assert(state.owner.query_resources(reply) == 0 && reply.sampled_at_ns == model::now);
        assert(reply.grants.used == 0 && reply.grants.capacity == control_wire::admission_capacity);
        assert(reply.sessions.used == 0 && reply.sessions.capacity == max_sessions);
        assert(reply.drawables.used == 0 && reply.drawables.capacity == surface_capacity);

        model::add(41, 17);
        u64 generation = 0;
        assert(state.owner.authorize(41, control_wire::client_role::application, generation) == 0);
        auto ticket = state.permissions.attach(41, generation);
        assert(ticket);
        auto session = state.manager.connect(41);
        for (u32 index = 0; index < single_session_surface_limit; ++index)
            assert(state.manager.create_window(session, {0, 0, 10, 10, window_role::normal, 0, 0}).valid());
        assert(!state.manager.create_window(session, {0, 0, 10, 10, window_role::normal, 0, 0}).valid());
        assert(state.owner.query_resources(reply) == 0);
        assert(reply.grants.used == 1 && reply.attached_grants.used == 1 && reply.sessions.used == 1 &&
               reply.windows.used == single_session_surface_limit && reply.drawables.used == single_session_surface_limit);
        assert(state.manager.disconnect(session));
        state.permissions.release(ticket);
        assert(state.owner.revoke(41, generation) == 0);
        assert(state.owner.query_resources(reply) == 0);
        assert(reply.grants.used == 0 && reply.attached_grants.used == 0 && reply.sessions.used == 0 &&
               reply.windows.used == 0 && reply.drawables.used == 0 && reply.pending_inputs.used == 0);
        mark("owner_reads_actual_drawable_saturation_and_recovery");
    }
    {
        world state;
        model::legacy_resources = true;
        control_wire::resource_response reply{};
        reply.sampled_at_ns = 88;
        assert(state.owner.query_resources(reply) == process_error_invalid && reply.sampled_at_ns == 88);
        assert(state.owner.live());
        model::add(41, 17);
        u64 generation = 0;
        assert(state.owner.authorize(41, control_wire::client_role::application, generation) == 0);
        mark("legacy_32_byte_error_preserves_control_and_previous_output");
    }
    {
        world state;
        model::corrupt_resources = true;
        control_wire::resource_response reply{};
        reply.sampled_at_ns = 99;
        assert(state.owner.query_resources(reply) == process_error_invalid && reply.sampled_at_ns == 99);
        assert(!state.owner.live() && model::count() == 0);
        mark("malformed_extended_reply_fails_closed");
    }
    {
        world state;
        model::replace_service_after_snapshot = true;
        control_wire::resource_response reply{};
        reply.sampled_at_ns = 1000;
        assert(state.owner.query_resources(reply) == process_error_denied && reply.sampled_at_ns == 1000);
        assert(!state.owner.live() && model::count() == 0);
        mark("replaced_service_generation_cannot_publish_old_snapshot");
    }
    {
        model::reset(); desktop_controller absent;
        control_wire::resource_response reply{};
        reply.sampled_at_ns = 47;
        assert(absent.query_resources(reply) == process_error_state && reply.sampled_at_ns == 47);
        world state(true);
        assert(model::channels[1].capacity == sizeof(control_wire::request));
        model::add(41, 17);
        u64 generation = 0;
        assert(state.owner.authorize(41, control_wire::client_role::application, generation) == 0);
        assert(state.owner.revoke(41, generation) == 0 && state.owner.live());
        mark("missing_provider_and_legacy_56_byte_channel");
    }
    {
        world state;
        model::delay_resource_reply = true;
        control_wire::resource_response reply{};
        reply.sampled_at_ns = 99;
        assert(state.owner.query_resources(reply) == thread_error_timeout && reply.sampled_at_ns == 99);
        assert(!state.owner.live() && model::count() == 0);
        mark("ready_resource_reply_cannot_extend_absolute_deadline");
    }
    std::puts("INTERACTIUM_CONTROL_GROUPS_PASSED=18");
}
