// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include "fixtures/interactium_peers.hpp"

namespace {
static clipboard_storage store;
static u8 expected[clipboard_limit];
constexpr u32 cap = capability_text_clipboard;
constexpr u32 desktop = capability_shell_windows;
constexpr u32 copy_code = 46, paste_code = 47;

u64 shortcut(service& model, peer& app, u64 object, u32 code, u32 mods = 2) {
    key(model, 1, code, mods);
    key(model, 2, code);
    assert(!app.call(message_type::input, object));
    const auto press = app.read<input_payload>();
    assert(press.kind == input_kind::key_press && press.code == code);
    assert(app.take(object, input_kind::key_release, code));
    return press.input_sequence;
}

i64 write_part(peer& app, u64 object, clipboard_part part, const u8* bytes, u32 amount,
               u32 capacity = 4096) {
    clipboard_packet packet{part, {}};
    assert(amount <= clipboard_chunk);
    if (amount) std::memcpy(packet.bytes, bytes, amount);
    return app.call(message_type::clipboard_write, object, &packet, sizeof(part) + amount, capacity);
}

i64 read_part(peer& app, u64 object, u64 seq, u32 offset = 0, u32 capacity = 4096) {
    const clipboard_part part{seq, offset, 0};
    return app.call(message_type::clipboard_read, object, &part, sizeof(part), capacity);
}

void copy(service& model, peer& app, u64 object, u32 size) {
    const u64 serial = shortcut(model, app, object, copy_code);
    u32 offset = 0;
    do {
        const u32 count = clipboard_amount(offset, size);
        assert(!write_part(app, object, {serial, offset, size}, expected + offset, count));
        offset += count;
    } while (offset < size);
    assert(write_part(app, object, {serial, 0, 0}, nullptr, 0) == -2);
}

void paste(service& model, peer& app, u64 object, u32 size) {
    const u64 serial = shortcut(model, app, object, paste_code);
    assert(write_part(app, object, {serial, 0, 0}, nullptr, 0) == -2);
    assert(read_part(app, object, serial, 0, 63) == -5);
    u32 offset = 0;
    do {
        assert(!read_part(app, object, serial, offset));
        const u32 count = clipboard_amount(offset, size);
        clipboard_part header{};
        assert(app.reply.type == message_type::clipboard_read &&
               app.reply.payload_length == sizeof(header) + count);
        std::memcpy(&header, app.body, sizeof(header));
        assert(header.input_sequence == serial && header.offset == offset && header.total == size);
        assert(!std::memcmp(app.body + sizeof(header), expected + offset, count));
        offset += count;
    } while (offset < size);
    assert(read_part(app, object, serial) == -2);
}
}

int main() {
    service model;
    model.attach_clipboard(store);
    model.advance_clock(10);
    admission_table grants;
    peer shell(model, grants, 5, 10, client_role::desktop, desktop, desktop);
    shell.create(window_role::desktop);
    peer notes(model, grants, 5, 11, client_role::application, cap, cap);
    const auto one = notes.create();
    assert(read_part(notes, one, 1) == -2);
    assert(read_part(shell, one, 1) == -4);
    key(model, 1, copy_code, 2);
    assert(write_part(notes, one, {1, 0, 0}, nullptr, 0) == -2);
    assert(!notes.call(message_type::input, one));
    const auto first = notes.read<input_payload>().input_sequence;
    assert(write_part(notes, one, {first + 1, 0, 0}, nullptr, 0) == -2);
    assert(read_part(notes, one, first) == -2);
    assert(write_part(notes, one, {first, 0, 0}, nullptr, 0, 55) == -5);
    assert(!write_part(notes, one, {first, 0, 0}, nullptr, 0));
    key(model, 1, copy_code, 2);
    assert(!notes.call(message_type::input, one));
    const auto repeated = notes.read<input_payload>().input_sequence;
    assert(write_part(notes, one, {repeated, 0, 0}, nullptr, 0) == -2);
    key(model, 2, copy_code);
    assert(notes.take(one, input_kind::key_release, copy_code));
    for (auto mods : {0u, 3u, 6u}) {
        const auto wrong = shortcut(model, notes, one, paste_code, mods);
        assert(read_part(notes, one, wrong) == -2);
    }
    paste(model, notes, one, 0);
    std::puts("PASS explicit input, modifiers, short replies, direction and no replay");

    std::memset(expected, 'm', sizeof(expected));
    const u8 unicode[]{0xe6, 0x9c, 0xa8, 0xf0, 0x9f, 0x8e, 0xb5};
    std::memcpy(expected + clipboard_chunk - 1, unicode, sizeof(unicode));
    copy(model, notes, one, clipboard_limit);
    peer demo(model, grants, 5, 12, client_role::application, cap, cap);
    const auto two = demo.create();
    paste(model, demo, two, clipboard_limit);
    std::puts("PASS one MiB overview, split UTF-8 and cross-application paste");

    const auto bad = [&](const u8* bytes, u32 total, u32 length) {
        const auto seq = shortcut(model, demo, two, copy_code);
        assert(write_part(demo, two, {seq, 0, total}, bytes, length) == -1);
        assert(write_part(demo, two, {seq, 0, 0}, nullptr, 0) == -2);
    };
    const u8 invalid[]{0xc0, 0xaf}, nul[]{'a', 0};
    bad(invalid, 2, 2);
    bad(nul, 2, 2);
    bad(expected, clipboard_limit + 1, clipboard_chunk);
    bad(expected, 2, 1);
    auto seq = shortcut(model, demo, two, copy_code);
    assert(!write_part(demo, two, {seq, 0, 5000}, expected, clipboard_chunk));
    assert(write_part(demo, two, {seq, clipboard_chunk, 5001}, expected, 5001 - clipboard_chunk) == -1);
    paste(model, demo, two, clipboard_limit);
    std::puts("PASS malformed UTF-8, NUL, size, partial writes and old snapshot");

    seq = shortcut(model, demo, two, paste_code);
    assert(read_part(notes, one, seq) == -2 && read_part(demo, one, seq) == -2);
    assert(read_part(demo, two, seq, 1) == -1);
    assert(!read_part(demo, two, seq));
    assert(!shell.manage(11, one, window_action::activate));
    assert(!shell.manage(12, two, window_action::activate));
    assert(read_part(demo, two, seq, clipboard_chunk) == -2);
    seq = shortcut(model, demo, two, paste_code);
    model.advance_clock(15000000010ULL);
    assert(read_part(demo, two, seq) == -2);
    seq = shortcut(model, demo, two, paste_code);
    demo.transport.generation++;
    assert(read_part(demo, two, seq) == -2);
    demo.transport.generation--;
    seq = shortcut(model, demo, two, paste_code);
    shell.transport.alive = false;
    assert(read_part(demo, two, seq) == -2);
    shell.transport.alive = true;
    std::puts("PASS wrong object, focus handoff, expiry and image identity");

    peer unrelated(model, grants, 9, 13, client_role::application, cap, cap);
    const auto foreign = unrelated.create();
    seq = shortcut(model, unrelated, foreign, paste_code);
    assert(read_part(unrelated, foreign, seq) == -2);
    unrelated.dispatcher.transport_closed();
    assert(!shell.manage(12, two, window_action::activate));
    notes.dispatcher.transport_closed();
    paste(model, demo, two, clipboard_limit);
    copy(model, demo, two, 0);
    paste(model, demo, two, 0);
    copy(model, demo, two, 10);
    seq = shortcut(model, demo, two, paste_code);
    shell.dispatcher.transport_closed();
    assert(read_part(demo, two, seq) == -2);
    assert(grants.revoke(5, 10, 7) == 0);
    peer next(model, grants, 5, 14, client_role::desktop, desktop, desktop);
    next.create(window_role::desktop);
    assert(!next.manage(12, two, window_action::activate));
    paste(model, demo, two, 0);
    std::puts("PASS separate issuers, owner exit, clearing, logout and new desktop");
}
