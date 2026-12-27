// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include <cassert>
#include <cstdio>
#include <cstring>
#include <vector>
#include "../src/user/interactium/client_gate.hpp"

using namespace xos;
using namespace xos::interactium;
using control_wire::client_role;

class transport final : public session_transport {
public:
    u64 owner;
    bool ended = false, drained = true;
    std::vector<u8> incoming, outgoing;
    explicit transport(u64 pid) : owner(pid) {}
    u64 authenticated_owner() const override { return owner; }
    bool closed() const override { return ended; }
    bool reply_drained() const override { return drained; }
    void close() override { ended = true; }
    i32 receive(u8* out, u32 capacity, u32& size) override {
        if (incoming.empty()) return transport_again;
        assert(incoming.size() <= capacity);
        size = static_cast<u32>(incoming.size());
        std::memcpy(out, incoming.data(), size); incoming.clear(); return static_cast<i32>(size);
    }
    i32 send(const u8* data, u32 size) override { outgoing.assign(data, data + size); return static_cast<i32>(size); }
    void message(message_type kind, u64 sequence, u64 session = 0, u64 object = 0,
                 const void* body = nullptr, u32 bytes = 0) {
        const wire_header header{protocol_version, u32(sizeof(wire_header) + bytes), kind, 0,
                                 sequence, session, object, bytes, 0};
        incoming.resize(sizeof(header) + bytes);
        std::memcpy(incoming.data(), &header, sizeof(header));
        if (bytes) std::memcpy(incoming.data() + sizeof(header), body, bytes);
    }
    wire_header header() const {
        assert(outgoing.size() >= sizeof(wire_header));
        wire_header value{}; std::memcpy(&value, outgoing.data(), sizeof(value)); return value;
    }
};

static u64 hello(client_gate& gate, transport& peer, u64 now) {
    const hello_payload body{protocol_version, 0, 800, 600};
    peer.message(message_type::hello, 1, 0, 0, &body, sizeof(body));
    assert(gate.step(now) == loop_result::progressed && gate.connected());
    assert(peer.header().type == message_type::hello_reply);
    return peer.header().session;
}
static window_id create(client_gate& gate, transport& peer, u64 session, u64 sequence,
                        i32 x, i32 y, u32 w, u32 h, u64 now) {
    const create_window_payload body{x, y, w, h, window_role::normal, 0, 0};
    peer.message(message_type::create_window, sequence, session, 0, &body, sizeof(body));
    assert(gate.step(now) == loop_result::progressed);
    status_payload status{};
    std::memcpy(&status, peer.outgoing.data() + sizeof(wire_header), sizeof(status));
    assert(status.result == 0 && peer.header().object != 0);
    return {peer.header().object};
}
static void mark(const char* name) { std::printf("PASS %s\n", name); }

int main() {
    {
        service model; admission_table permissions; client_gate gate(model); transport attacker(99);
        assert(!gate.bind(attacker, permissions, 99, 1, 10));
        assert(!gate.active() && model.rebuild() == 0);
        assert(permissions.observe_resources().attached_grants == 0);
        assert(permissions.authorize(1, 41, 7, client_role::application, 1) == 0);
        assert(!gate.bind(attacker, permissions, 41, 7, 10));
        transport valid(41);
        assert(!gate.bind(valid, permissions, 41, 8, 10));
        assert(gate.bind(valid, permissions, 41, 7, 10));
        assert(permissions.observe_resources().attached_grants == 1);
        assert(model.observe_resources().sessions.used == 0);
        mark("explicit_pid_image_authority_and_spoofed_peer_denied");
    }
    {
        service model; admission_table permissions;
        assert(permissions.authorize(1, 41, 1, client_role::application, 1) == 0);
        client_gate one(model), two(model), three(model), four(model);
        transport a(41), b(41), c(41), d(41);
        assert(one.bind(a, permissions, 41, 1, 100));
        assert(!two.bind(b, permissions, 41, 1, 100));
        assert(!three.bind(c, permissions, 41, 1, 100));
        assert(!four.bind(d, permissions, 41, 1, 100));
        assert(one.step(100 + control_wire::handshake_ns - 1) == loop_result::again);
        assert(one.step(100 + control_wire::handshake_ns) == loop_result::session_closed);
        assert(a.ended && !one.active());
        assert(permissions.observe_resources().attached_grants == 0);
        assert(two.bind(b, permissions, 41, 1, 100 + control_wire::handshake_ns));
        hello(two, b, 101 + control_wire::handshake_ns);
        assert(two.step(100 + 20 * control_wire::handshake_ns) == loop_result::again && two.connected());
        assert(permissions.observe_resources().attached_grants == 1);
        assert(model.observe_resources().sessions.used == 1);
        mark("four_idle_channels_one_slot_exact_deadline_and_valid_hello");
    }
    {
        admission_table permissions;
        for (u64 p = 41; p < 44; ++p) assert(permissions.authorize(1, p, 1, client_role::application, 1) == 0);
        assert(permissions.authorize(1, 44, 1, client_role::application, 1) == process_error_resources);
        assert(permissions.authorize(1, 50, 1, client_role::desktop, 1) == 0);
        assert(permissions.authorize(1, 51, 1, client_role::desktop, 1) == process_error_resources);
        assert(permissions.authorize(2, 41, 1, client_role::application, 1) == process_error_busy);
        const auto saturated = permissions.observe_resources();
        assert(saturated.desktop_limit == 1 && saturated.desktop_grants == saturated.desktop_limit);
        assert(saturated.application_limit == 3 && saturated.application_grants == saturated.application_limit);
        assert(saturated.attached_grants == 0);
        assert(saturated.desktop_capacity_denials == 1 && saturated.application_capacity_denials == 1);
        assert(permissions.revoke(2, 41, 1) == process_error_denied);
        assert(permissions.observe_resources().application_grants == 3);
        assert(permissions.revoke(1, 41, 1) == 0);
        assert(permissions.observe_resources().application_grants == 2);
        assert(permissions.authorize(1, 44, 1, client_role::application, 1) == 0);
        assert(permissions.observe_resources().application_grants == 3);
        mark("desktop_reservation_and_bounded_per_instance_grants");
    }
    {
        service model; admission_table permissions; client_gate gate(model); transport peer(41);
        assert(permissions.authorize(1, 41, 3, client_role::desktop, 1) == 0);
        assert(gate.bind(peer, permissions, 41, 3, 10));
        const auto session = hello(gate, peer, 11);
        const auto window = create(gate, peer, session, 2, 0, 0, 800, 600, 12);
        assert(model.get_window(window)->focused);
        display_event key{}; key.kind = 1; key.code = 30;
        assert(model.queue_input(key));
        assert(model.observe_resources().input_queue.used == 1);
        assert(permissions.revoke(2, 41, 3) == process_error_denied);
        assert(permissions.revoke(1, 41, 2) == process_error_denied);
        assert(permissions.revoke(1, 41, 3) == 0);
        assert(gate.step(13) == loop_result::session_closed && peer.ended);
        assert(model.get_window(window) == nullptr && model.rebuild() == 0);
        const auto recovered = model.observe_resources();
        assert(recovered.sessions.used == 0 && recovered.windows.used == 0 && recovered.input_queue.used == 0);
        assert(permissions.observe_resources().desktop_grants == 0);
        assert(permissions.observe_resources().attached_grants == 0);
        assert(!model.queue_input(key));
        assert(permissions.authorize(1, 41, 4, client_role::desktop, 1) == 0);
        transport replacement(41); client_gate fresh(model);
        assert(!fresh.bind(replacement, permissions, 41, 3, 14));
        assert(fresh.bind(replacement, permissions, 41, 4, 14));
        const auto next = hello(fresh, replacement, 15);
        assert(next != session);
        mark("revoke_clears_windows_input_old_generation_and_session");
    }
    {
        service model; admission_table permissions; client_gate desk(model), app(model);
        transport d(50), a(41);
        assert(permissions.authorize(1, 50, 1, client_role::desktop, 1) == 0);
        assert(permissions.authorize(2, 41, 1, client_role::application, 1) == 0);
        assert(desk.bind(d, permissions, 50, 1, 1));
        const auto ds = hello(desk, d, 2);
        const auto desktop = create(desk, d, ds, 2, 0, 0, 400, 600, 3);
        assert(app.bind(a, permissions, 41, 1, 4));
        const auto as = hello(app, a, 5);
        const auto application = create(app, a, as, 2, 500, 20, 100, 100, 6);
        assert(model.get_window(application)->focused);
        display_event click{}; click.kind = 3; click.buttons = 1; click.x = 300; click.y = 500;
        assert(model.queue_input(click) && model.get_window(desktop)->focused);
        click.buttons = 0; assert(model.queue_input(click));
        const auto cover = create(app, a, as, 3, 0, 0, 800, 600, 7);
        assert(!model.get_window(cover)->focused && model.get_window(desktop)->focused);
        assert(model.hit_test(300, 500).id == desktop);
        a.message(message_type::focus, 4, as, cover.value);
        assert(app.step(8) == loop_result::progressed);
        status_payload denied{}; std::memcpy(&denied, a.outgoing.data() + sizeof(wire_header), sizeof(denied));
        assert(denied.result != 0 && model.get_window(desktop)->focused);
        // A real click in the original application's visible area may focus it.
        click.buttons = 1; click.x = 510; click.y = 30;
        assert(model.queue_input(click) && model.get_window(application)->focused);
        permissions.revoke_issuer(2);
        assert(app.step(9) == loop_result::session_closed && model.get_window(application) == nullptr);
        assert(desk.step(9) == loop_result::again && model.get_window(desktop)->focused);
        permissions.clear(); assert(desk.step(10) == loop_result::session_closed);
        mark("one_launch_activation_background_cover_denied_real_click_and_launcher_revoke");
    }
    {
        service model; admission_table permissions; client_gate first(model); transport peer(41);
        assert(permissions.authorize(1, 41, 1, client_role::application, 1) == 0);
        assert(first.bind(peer, permissions, 41, 1, 10));
        const auto session = hello(first, peer, 11);
        create(first, peer, session, 2, 0, 0, 100, 100, 12);
        // Disconnect after the original hello deadline still preserves its ack
        // until drained, with a separate bounded close deadline.
        peer.drained = false;
        const auto later = 10 + 3 * control_wire::handshake_ns;
        peer.message(message_type::disconnect, 3, session);
        assert(first.step(later) == loop_result::progressed && !peer.ended);
        assert(first.step(later + 1) == loop_result::again && !peer.ended);
        peer.drained = true;
        assert(first.step(later + 2) == loop_result::session_closed && peer.ended);
        transport reopened(41); client_gate next(model);
        assert(next.bind(reopened, permissions, 41, 1, later + 3));
        const auto new_session = hello(next, reopened, later + 4);
        const auto window = create(next, reopened, new_session, 2, 0, 0, 100, 100, later + 5);
        assert(!model.get_window(window)->focused);
        mark("disconnect_ack_drains_and_reconnect_does_not_refresh_activation");
    }
    {
        service model; admission_table permissions; client_gate gate(model); transport peer(41);
        assert(permissions.authorize(1, 41, 1, client_role::application, 1) == 0);
        assert(gate.bind(peer, permissions, 41, 1, 20));
        assert(gate.step(19) == loop_result::session_closed && peer.ended);
        transport malformed(41); assert(gate.bind(malformed, permissions, 41, 1, 21));
        malformed.incoming.assign(1, 0xff);
        assert(gate.step(22) == loop_result::protocol_error && !gate.active());
        transport exiting(41); assert(gate.bind(exiting, permissions, 41, 1, 23));
        exiting.ended = true;
        assert(gate.step(24) == loop_result::session_closed);
        mark("clock_rollback_malformed_input_and_peer_close_reclaim");
    }
    std::puts("INTERACTIUM_ADMISSION_GROUPS_PASSED=7");
}
