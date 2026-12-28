// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include "fixtures/interactium_peers.hpp"

namespace {
constexpr u32 consumer = capability_input_state | capability_appearance;
constexpr u32 publisher = consumer | capability_shell_windows;
constexpr auto night = appearance_scheme::midnight;
constexpr auto day = appearance_scheme::daybreak;

i64 publish(peer& client, u64 window, appearance_scheme scheme, u32 cap = 4096, u32 reserved = 0) {
    const appearance_payload value{scheme, reserved};
    return client.call(message_type::publish_appearance, window, &value, sizeof(value), cap);
}
input_state_reply sample(peer& client, u64 window, u64 revision = 0, appearance_scheme scheme = night) {
    assert(!client.call(message_type::input_appearance, window));
    const auto reply = client.read<input_appearance_reply>();
    assert(client.reply.type == message_type::input_appearance && client.reply.object == window);
    assert(reply.appearance.revision == revision && reply.appearance.value.scheme == scheme);
    assert(!reply.appearance.value.reserved && !reply.input.reserved);
    return reply.input;
}
}

int main() {
    service model;
    admission_table grants;
    peer shell(model, grants, 5, 10, client_role::desktop, publisher, publisher);
    const auto desktop = shell.create(window_role::desktop);
    peer notes(model, grants, 5, 11, client_role::application, publisher, consumer);
    const auto first = notes.create();
    sample(notes, first);
    assert(publish(notes, first, day) == -2);
    assert(publish(notes, desktop, day) == -2);
    assert(publish(shell, first, day) == -2);
    assert(publish(shell, desktop, day, 55) == -5);
    sample(notes, first);
    assert(publish(shell, desktop, appearance_scheme(2)) == -1);
    assert(publish(shell, desktop, night, 4096, 1) == -1);
    assert(shell.call(message_type::publish_appearance, desktop) == -1);
    assert(!publish(shell, desktop, day));
    assert(!publish(shell, desktop, day));
    sample(notes, first, 1, day);
    assert(!notes.call(message_type::input_state, first));
    assert(notes.read<input_state_reply>().flags == input_focused);
    std::puts("PASS desktop ownership, short replies, valid scheme, idempotence, old op27");

    key(model, 1, 36);
    assert(notes.call(message_type::input_appearance, first, nullptr, 0, 119) == -5);
    const auto event = sample(notes, first, 1, day);
    assert(event.flags == (input_focused | input_present) && event.event.code == 36);
    assert(event.event.kind == input_kind::key_press && event.event.input_sequence);
    assert(sample(notes, first, 1, day).flags == input_focused);
    key(model, 2, 36);
    assert(notes.take(first, input_kind::key_release, 36));
    peer demo(model, grants, 5, 12, client_role::application, consumer, consumer);
    const auto second = demo.create();
    assert(notes.call(message_type::input_appearance, second) == -2);
    sample(demo, second, 1, day);
    assert(!publish(shell, desktop, night));
    sample(notes, first, 2);
    sample(demo, second, 2);
    demo.transport.generation++;
    sample(demo, second);
    demo.transport.generation--;
    shell.transport.alive = false;
    sample(notes, first);
    assert(publish(shell, desktop, day) == -2);
    shell.transport.alive = true;
    sample(demo, second, 2);
    std::puts("PASS two consumers, one input delivery, window and generation checks");

    peer foreign(model, grants, 9, 13, client_role::application, consumer, consumer);
    sample(foreign, foreign.create());
    foreign.dispatcher.transport_closed();
    assert(!grants.revoke(9, 13, 7));
    peer legacy(model, grants, 5, 14, client_role::application, capability_appearance, 0);
    const auto third = legacy.create();
    assert(legacy.call(message_type::input_appearance, third) == -4);
    assert(publish(legacy, third, night) == -4);
    legacy.dispatcher.transport_closed();
    demo.dispatcher.transport_closed();
    sample(notes, first, 2);
    assert(!shell.call(message_type::destroy_window, desktop));
    sample(notes, first);
    const auto replacement = shell.create(window_role::desktop);
    assert(publish(shell, desktop, day) == -2);
    assert(!publish(shell, replacement, day));
    sample(notes, first, 3, day);
    shell.dispatcher.transport_closed();
    sample(notes, first);
    assert(!grants.revoke(5, 10, 7));
    peer next(model, grants, 5, 20, client_role::desktop, publisher, publisher);
    const auto fresh = next.create(window_role::desktop);
    sample(notes, first);
    assert(!publish(next, fresh, night));
    sample(notes, first, 4);
    std::puts("PASS separate issuers, negotiation, subscriber exit, window release, logout and reconnect");
}
