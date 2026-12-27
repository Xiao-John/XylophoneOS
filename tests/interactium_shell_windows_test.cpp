// SPDX-License-Identifier: LicenseRef-MITNC-1.0
// Use the real dispatcher, grant table, window manager and input queue.
#include <cassert>
#include <initializer_list>
#include <cstdio>
#include <cstring>
#include "../src/user/interactium/dispatcher.hpp"

using namespace xos;
using namespace xos::interactium;
using control_wire::client_role;

namespace {
struct endpoint final : session_transport {
    u64 pid = 0, generation = 0;
    bool alive = true;
    u64 authenticated_owner() const override { return pid; }
    bool authenticates_image(u64 owner, u64 image) const override {
        return alive && pid == owner && generation == image;
    }
    bool closed() const override { return !alive; }
    bool reply_drained() const override { return true; }
    i32 receive(u8*, u32, u32&) override { return transport_again; }
    i32 send(const u8*, u32) override { return transport_again; }
};

struct peer {
    endpoint transport;
    protocol_dispatcher dispatcher;
    u64 sequence = 0;
    wire_header reply{};
    u8 body[sizeof(application_windows_reply)]{};
    peer(service& model, admission_table& grants, u64 issuer, u64 pid, client_role role,
         u32 requested, u32 granted) : dispatcher(model, pid) {
        transport.pid = pid;
        transport.generation = 7;
        assert(grants.authorize(issuer, pid, 7, role, 1) == 0);
        const auto ticket = grants.attach(pid, 7, &transport);
        assert(ticket);
        dispatcher.bind(model, pid, true, &grants, ticket);
        const hello_payload hello{1, requested, 800, 600};
        assert(call(message_type::hello, 0, &hello, sizeof(hello)) == 0);
        assert(reply.type == message_type::hello_reply && read<hello_reply_payload>().capabilities == granted);
    }
    template<class T> T read() const {
        assert(reply.payload_length == sizeof(T));
        T result{};
        std::memcpy(&result, body, sizeof(T));
        return result;
    }
    i64 call(message_type type, u64 object, const void* data = nullptr, u32 bytes = 0, u32 capacity = 4096) {
        u8 request[4096]{}, response[4096]{};
        u32 size = 0;
        const wire_header header{protocol_version, u32(sizeof(wire_header)) + bytes, type, 0, ++sequence,
                                 dispatcher.session().value, object, bytes, 0};
        std::memcpy(request, &header, sizeof(header));
        if (bytes) std::memcpy(request + sizeof(header), data, bytes);
        const auto status = dispatcher.dispatch(request, header.size, response, capacity, size);
        if (status) { assert(!size); return status; }
        std::memcpy(&reply, response, sizeof(reply));
        assert(reply.sequence == sequence && reply.size == size && size == sizeof(reply) + reply.payload_length);
        assert(reply.payload_length <= sizeof(body));
        std::memcpy(body, response + sizeof(reply), reply.payload_length);
        return reply.type == message_type::ack ? read<status_payload>().result : 0;
    }
    u64 create(window_role role = window_role::normal, i32 x = 10) {
        const create_window_payload request{x, 10, 20, 20, role, 0, 0};
        assert(!call(message_type::create_window, 0, &request, sizeof(request)));
        return reply.object;
    }
    i64 list(u64 pid, u64 generation = 7) {
        const application_windows_payload query{pid, generation};
        return call(message_type::application_windows, 0, &query, sizeof(query));
    }
    application_windows_reply windows(u64 pid) {
        assert(!list(pid) && reply.type == message_type::application_windows && !reply.object);
        const auto answer = read<application_windows_reply>();
        assert(!answer.reserved && answer.count <= max_windows_per_session);
        const application_window empty{};
        for (u32 i = answer.count; i < max_windows_per_session; ++i)
            assert(!std::memcmp(&answer.windows[i], &empty, sizeof(empty)));
        return answer;
    }
    i64 manage(u64 pid, u64 object, window_action action, u64 generation = 7, u32 capacity = 4096) {
        const manage_window_payload operation{pid, generation, action, 0};
        return call(message_type::manage_window, object, &operation, sizeof(operation), capacity);
    }
    bool take(u64 object, input_kind kind, u32 code = 0) {
        if (call(message_type::input, object)) return false;
        const auto input = read<input_payload>();
        return input.kind == kind && input.code == code && input.input_sequence;
    }
    bool empty(u64 object) { return call(message_type::input, object) == -3; }
};

static surface_pool pool;
static u32 pixels[64 * 64];
void mark(const char* label) { std::printf("PASS %s\n", label); }
void key(service& model, u32 kind, u32 code, u32 modifiers = 0) {
    display_event event{};
    event.kind = kind; event.code = code; event.modifiers = modifiers;
    event.sequence = 1;
    assert(model.queue_input(event));
}
}

int main() {
    {
        service legacy;
        admission_table table;
        peer shell(legacy, table, 4, 70, client_role::desktop, 0, 0);
        peer app(legacy, table, 4, 71, client_role::application, capability_shell_windows, 0);
        const auto forged_role = app.create(window_role::desktop);
        const auto normal = app.create();
        assert(shell.list(71) == -2 && app.list(70) == -2);
        assert(app.manage(71, forged_role, window_action::activate) == -2);
        key(legacy, 1, 15, 4); key(legacy, 2, 15);
        assert(app.take(normal, input_kind::key_press, 15) && app.take(normal, input_kind::key_release, 15));
        assert(legacy.get_window({normal})->focused);
        protocol_dispatcher raw(legacy, 72);
        struct hello_packet { wire_header header; hello_payload hello; };
        const hello_packet invalid{{1, sizeof(hello_packet), message_type::hello, 0, 1, 0, 0, sizeof(hello_payload), 0},
                                   {1, 1u << 31, 800, 600}};
        u8 reply[256]{};
        u32 size = 0;
        assert(raw.dispatch(reinterpret_cast<const u8*>(&invalid), sizeof(invalid), reply, sizeof(reply), size) ==
               static_cast<i32>(dispatch_result::unsupported));
        assert(!size && !raw.connected());
        mark("no_implicit_shell_role_unknown_capabilities_and_original_tab_routing");
    }
    service model(pool);
    admission_table grants;
    peer shell(model, grants, 2, 11, client_role::desktop, known_capabilities,
               capability_shell_windows | capability_close_event | capability_input_state);
    peer app(model, grants, 2, 12, client_role::application, known_capabilities,
             capability_close_event | capability_input_state);
    peer other(model, grants, 2, 13, client_role::application, 0, 0);
    peer foreign(model, grants, 3, 14, client_role::application, capability_shell_windows, 0);
    const auto desktop = shell.create(window_role::desktop);
    const auto overlay = app.create(window_role::overlay);
    const auto stale = app.create();
    const auto one = app.create();
    assert(!app.call(message_type::destroy_window, stale));
    const auto two = app.create(window_role::normal, -3);
    const auto three = other.create();
    const auto elsewhere = foreign.create();
    assert(other.call(message_type::input_state, three) == i64(dispatch_result::unsupported));
    assert(app.call(message_type::input_state, three) == i64(dispatch_result::denied));
    assert(!app.call(message_type::input_state, one));
    const auto idle = app.read<input_state_reply>();
    const input_state_reply empty_state{};
    assert(!std::memcmp(&idle, &empty_state, sizeof(idle)));
    assert(!shell.manage(12, one, window_action::activate));
    key(model, 1, 30);
    assert(app.call(message_type::input_state, one, nullptr, 0,
                    sizeof(wire_header) + sizeof(input_state_reply) - 1) == i64(dispatch_result::resources));
    assert(!app.call(message_type::input_state, one));
    const auto down = app.read<input_state_reply>();
    assert(down.flags == (input_focused | input_present) && !down.reserved &&
           down.event.kind == input_kind::key_press && down.event.code == 30);
    assert(!shell.manage(12, two, window_action::activate));
    key(model, 2, 30);
    assert(!app.call(message_type::input_state, one));
    const auto up = app.read<input_state_reply>();
    assert(up.flags == input_present && up.event.kind == input_kind::key_release &&
           up.event.code == 30 && up.event.input_sequence > down.event.input_sequence);
    assert(!app.call(message_type::input_state, two) && app.read<input_state_reply>().flags == input_focused);
    assert(!shell.manage(13, three, window_action::activate));
    mark("focus_snapshot_includes_idle_windows_and_preserves_press_ownership");
    const auto list = shell.windows(12);
    assert(list.count == 2 && list.windows[0].object == one && list.windows[1].object == two);
    assert(list.windows[0].flags == (window_visible | window_accepts_close));
    assert(list.windows[1].x == -3 && list.windows[1].y == 10 && list.windows[1].width == 20 &&
           list.windows[1].height == 20 && !list.windows[1].reserved);
    assert(app.list(13) == -2 && shell.list(11) == -2 && shell.list(12, 8) == -2 && shell.list(14) == -2);
    assert(shell.list(0) == -1 && shell.list(12, 0) == -1);
    assert(shell.manage(12, two, window_action::activate, 8) == -2);
    assert(shell.manage(12, three, window_action::activate) == -2);
    for (u64 id : {desktop, overlay, stale, elsewhere})
        assert(shell.manage(12, id, window_action::activate) == -2);
    assert(shell.manage(14, elsewhere, window_action::activate) == -2);
    assert(app.manage(13, three, window_action::minimize) == -2);
    assert(shell.call(message_type::focus, one) == -2);
    const close_payload close{};
    assert(shell.call(message_type::close_request, one, &close, sizeof(close)) == -2);
    assert(shell.manage(13, three, window_action::request_close) == -4);
    const application_windows_payload query{12, 7};
    assert(shell.call(message_type::application_windows, one, &query, sizeof(query)) == -1);
    assert(shell.call(message_type::application_windows, 0, &query, sizeof(query) - 1) == -1);
    assert(shell.call(message_type::application_windows, 0, &query, sizeof(query), 311) == -5);
    manage_window_payload operation{12, 7, window_action::minimize, 1};
    assert(shell.call(message_type::manage_window, one, &operation, sizeof(operation)) == -1);
    assert(shell.manage(12, one, static_cast<window_action>(99)) == -1);
    assert(shell.manage(12, one, window_action::minimize, 7, 55) == -5);
    assert(model.get_window({one})->visible);
    mark("grant_issuer_owner_generation_role_exact_wire_and_short_replies");

    assert(!shell.manage(12, one, window_action::activate));
    assert(model.hit_test(12, 12).id.value == one);
    const u32 sample = 0xff21a154;
    const tile_payload tile{1, 2, 2, 1, 1, 168, 4, 0};
    assert(model.begin_frame(app.dispatcher.session(), {one}));
    assert(model.write_tile(app.dispatcher.session(), {one}, tile, reinterpret_cast<const u8*>(&sample), 4));
    assert(model.accept_frame(app.dispatcher.session(), {one}, 1));
    display_event mouse{};
    mouse.kind = 3; mouse.sequence = 1; mouse.x = 12; mouse.y = 12; mouse.buttons = 1;
    assert(model.queue_input(mouse));
    assert(!shell.manage(12, one, window_action::minimize));
    assert(!model.get_window({one})->visible && model.hit_test(12, 12).id.value != one);
    assert(shell.windows(12).windows[0].flags == (window_minimized | window_accepts_close));
    mouse.buttons = 0;
    assert(!model.queue_input(mouse));
    assert(app.empty(one) && other.empty(three) && foreign.empty(elsewhere));
    const configure_payload shown{0, 10, 10, 20, 20, flag_visible, 0};
    assert(!app.call(message_type::configure, one, &shown, sizeof(shown)));
    assert(!model.get_window({one})->visible && shell.manage(12, one, window_action::activate) == -2);
    assert(!shell.manage(12, one, window_action::restore));
    assert(model.get_window({one})->focused && model.compose(pixels, 64, 64, 0));
    assert(pixels[12 * 64 + 12] == (sample & 0xffffff));
    auto hidden = shown; hidden.flags = 0;
    assert(!app.call(message_type::configure, one, &hidden, sizeof(hidden)));
    assert(!shell.manage(12, one, window_action::minimize));
    assert(!shell.manage(12, one, window_action::restore));
    assert(!model.get_window({one})->visible && !model.get_window({one})->minimized);
    assert(shell.manage(12, one, window_action::activate) == -2);
    assert(!app.call(message_type::configure, one, &shown, sizeof(shown)));
    mark("separate_hide_minimize_restore_pixels_and_pointer_capture");

    assert(!shell.manage(12, one, window_action::request_close));
    assert(shell.manage(12, one, window_action::request_close) == -3);
    assert(shell.call(message_type::input, one) == -2 && app.empty(two));
    assert(!shell.manage(12, one, window_action::minimize));
    assert(app.call(message_type::input, one, nullptr, 0, 95) == -5);
    assert(app.take(one, input_kind::close) && app.empty(one));
    assert(!shell.manage(12, one, window_action::restore));
    assert(!shell.manage(12, one, window_action::request_close));
    for (u32 i = 0; i < display_event_capacity + 4; ++i) key(model, 1, 35);
    assert(app.take(one, input_kind::close));
    assert(!app.call(message_type::configure, one, &hidden, sizeof(hidden)));
    assert(!app.call(message_type::configure, one, &shown, sizeof(shown)));
    assert(model.get_window({one}) && app.empty(one));
    mark("opt_in_close_cancellation_survives_hide_and_queue_pressure");

    assert(!shell.manage(12, one, window_action::activate));
    key(model, 1, 56, 4); key(model, 1, 15, 4); key(model, 1, 15, 4);
    assert(model.get_window({two})->focused);
    key(model, 2, 56); key(model, 2, 15);
    assert(app.take(one, input_kind::key_press, 56) && app.take(one, input_kind::key_release, 56));
    assert(app.empty(one) && app.empty(two));
    key(model, 1, 15, 4); key(model, 2, 15, 4);
    assert(model.get_window({three})->focused && other.empty(three));
    key(model, 1, 15, 4); key(model, 2, 15);
    assert(model.get_window({one})->focused && foreign.empty(elsewhere));
    assert(!shell.manage(12, two, window_action::minimize));
    assert(!shell.manage(13, three, window_action::minimize));
    key(model, 1, 15, 4); key(model, 2, 15);
    assert(app.take(one, input_kind::key_press, 15) && app.take(one, input_kind::key_release, 15));
    assert(!shell.manage(13, three, window_action::restore));
    key(model, 1, 15); key(model, 1, 15, 4); key(model, 2, 15);
    assert(model.get_window({three})->focused);
    assert(other.take(three, input_kind::key_press, 15) && other.take(three, input_kind::key_press, 15));
    assert(other.take(three, input_kind::key_release, 15));
    mark("alt_tab_wrap_repeat_release_owner_and_unhandled_tab");

    app.transport.generation = 8;
    assert(shell.list(12) == -2 && shell.manage(12, one, window_action::activate) == -2);
    app.transport.generation = 7;
    shell.transport.alive = false;
    assert(shell.list(12) == -2 && shell.manage(13, three, window_action::minimize) == -2);
    shell.transport.alive = true;
    assert(!grants.revoke(2, 12, 7));
    assert(shell.list(12) == -2 && shell.manage(12, one, window_action::activate) == -2);
    assert(!grants.authorize(2, 12, 7, client_role::application, 1));
    assert(grants.attach(12, 7, &app.transport));
    assert(shell.list(12) == -2);
    assert(!grants.revoke(2, 11, 7) && shell.list(13) == -2);
    assert(shell.manage(13, three, window_action::request_close) == -2);
    key(model, 1, 15, 4); key(model, 2, 15);
    assert(other.take(three, input_kind::key_press, 15) && other.take(three, input_kind::key_release, 15));
    for (auto* p : {&app, &other, &foreign, &shell}) p->dispatcher.transport_closed();
    const auto reclaimed = model.observe_resources();
    assert(!reclaimed.sessions.used && !reclaimed.windows.used && !reclaimed.input_queue.used &&
           !reclaimed.drawable_surfaces.used);
    mark("target_replacement_disconnect_revoke_reattach_and_exact_cleanup");
}
