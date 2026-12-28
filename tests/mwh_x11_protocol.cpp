// SPDX-License-Identifier: LicenseRef-MITNC-1.0
// Drive the production X11 framer with a memory surface. The guest runner
// separately checks the native IPC path and an unmodified libxcb client.
#include "x11_protocol.hpp"
#include <cassert>
#include <cstdio>
#include <initializer_list>

using namespace xos;
using namespace xos::mwh::x11;

namespace {
constexpr u32 window_id = 0x200000, gc_id = 0x200001;
struct software_surface {
    bool mapped = false, allow = true, pending = false, live = true, focused = true;
    window geometry{};
    u32 configurations = 0;
    u32 commits = 0, paints = 0, color = 0;
    rect last{};
    u32 canvas[320 * 200]{};
    u32 uploads = 0;
    void image(rect r, const u8* first, u32 pitch) {
        assert(mapped && r.width && r.height &&
               r.x + r.width <= geometry.width && r.y + r.height <= geometry.height);
        assert(pitch >= 4 * r.width);
        copy_z_pixmap(canvas, geometry.width, r, first, pitch);
        last = r;
        ++uploads;
    }
    interactium::input_payload next{};
    bool create(const window& win) {
        assert(!mapped && win.id >= window_id && win.width <= 320 && win.height <= 200);
        geometry = win;
        return mapped = allow;
    }
    bool configure(const window& win) {
        assert(mapped && win.id == geometry.id && win.width <= 320 && win.height <= 200);
        ++configurations;
        if (!allow) return false;
        align_pixels(canvas, geometry.width, geometry.height, win);
        geometry = win;
        return true;
    }
    bool destroy() { assert(mapped); mapped = false; return true; }
    void paint(rect r, u32 pixel) {
        assert(mapped && r.width && r.height &&
               r.x + r.width <= geometry.width && r.y + r.height <= geometry.height);
        for (u32 y = r.y; y < r.y + r.height; ++y)
            for (u32 x = r.x; x < r.x + r.width; ++x)
                canvas[geometry.width * y + x] = pixel | 0xff000000u;
        last = r; color = pixel; ++paints;
    }
    bool present() { ++commits; return live; }
    i64 poll(interactium::input_payload& e, u32& time, bool& focus) {
        assert(mapped);
        if (!live) return -5;
        focus = focused;
        if (!pending) return -11;
        pending = false; e = next; time = 0xabcde;
        return 0;
    }
};

struct scenario {
    connection<software_surface> wire;
    software_surface screens[window_limit]{};
    software_surface& output = screens[0];
    u8 buffer[4096]{};
    void send(const u8* p, u32 n) {
        for (u32 i = 0; i < n; ++i) assert(wire.send(screens, p + i, 1) == 1);
    }
    void read(u32 n) {
        for (u32 i = 0; i < n; ++i) assert(wire.receive(screens, buffer + i, 1) == 1);
    }
    void empty() { assert(wire.receive(screens, buffer, sizeof(buffer)) == -11); }
    void error(u8 opcode, u8 code) {
        read(32); assert(buffer[0] == 0 && buffer[1] == code && buffer[10] == opcode);
    }
    void start() {
        u8 hello[12] = {'l', 0, 11};
        send(hello, 11); empty();
        send(hello + 11, 1);
        read(132);
        assert(buffer[0] == 1 && get16(buffer + 2) == 11 && get16(buffer + 6) == 31);
        assert(get32(buffer + 12) == window_id && get32(buffer + 16) == 0x1fffff);
        assert(get16(buffer + 26) == 4096 && buffer[28] == 1 && buffer[29] == 2);
        assert(buffer[30] == 0 && buffer[52] == 24 && buffer[53] == 32 && buffer[54] == 32);
        assert(get32(buffer + 60) == 0x100 && get16(buffer + 80) == 800 && get16(buffer + 82) == 600);
        assert(get32(buffer + 92) == get32(buffer + 108) && buffer[98] == 24 && buffer[112] == 4);
        empty();
    }
    void op(u8 code, u32 id) {
        u8 request[8] = {code, 0, 2};
        put32(request + 4, id); send(request, sizeof(request));
    }
    void configure(u32 mask, std::initializer_list<u32> values, u32 id = window_id) {
        u8 request[40] = {12};
        const u32 size = 12 + u32(values.size()) * 4;
        assert(size <= sizeof(request));
        put16(request + 2, size / 4);
        put32(request + 4, id);
        put16(request + 8, mask);
        u32 offset = 12;
        for (auto value : values) {
            put32(request + offset, value);
            offset += 4;
        }
        send(request, size);
    }
    void configured(i32 x, i32 y, u32 width, u32 height, bool expose) {
        read(32);
        assert(buffer[0] == 22 && get32(buffer + 4) == window_id && get32(buffer + 8) == window_id);
        assert(!get32(buffer + 12) && coordinate(buffer + 16) == x && coordinate(buffer + 18) == y);
        assert(get16(buffer + 20) == width && get16(buffer + 22) == height && !get32(buffer + 24));
        if (expose) {
            const auto sequence = get16(buffer + 2);
            read(32);
            assert(buffer[0] == 12 && get16(buffer + 2) == sequence &&
                   get32(buffer + 4) == window_id && !get32(buffer + 8));
            assert(get16(buffer + 12) == width && get16(buffer + 14) == height && !get16(buffer + 16));
        }
        empty();
    }
    void create(u32 id = window_id, u32 events = 0x2804f, u32 background = 0x123456) {
        u8 request[40] = {1, 24, 10};
        put32(request + 4, id); put32(request + 8, 0x100);
        put16(request + 12, 0xfffd); put16(request + 14, 8);
        put16(request + 16, 320); put16(request + 18, 200);
        put16(request + 22, 1); put32(request + 24, 0x102);
        put32(request + 28, 0x802); put32(request + 32, background); put32(request + 36, events);
        send(request, sizeof(request));
    }
    void map() {
        op(8, window_id); read(64);
        assert(buffer[0] == 19 && get32(buffer + 8) == window_id && buffer[32] == 12);
        assert(get16(buffer + 44) == 320 && get16(buffer + 46) == 200 && output.color == 0x123456);
        assert(output.mapped && output.commits == 1);
        assert(output.geometry.x == -3 && output.geometry.y == 8);
    }
};

void resources_and_clipping() {
    scenario s; s.start();
    s.op(8, 0); s.error(8, 3);
    s.create(); s.create(); s.error(1, 14);
    s.output.allow = false; s.op(8, window_id); s.error(8, 11); assert(!s.output.mapped);
    s.output.allow = true; s.map(); s.op(8, window_id); s.empty();
    u8 gc[20] = {55, 0, 5};
    put32(gc + 4, gc_id); put32(gc + 8, window_id); put32(gc + 12, 4); put32(gc + 16, 0xabcdef);
    s.send(gc, sizeof(gc)); s.send(gc, sizeof(gc)); s.error(55, 14);
    u8 draw[28] = {70, 0, 7};
    put32(draw + 4, window_id); put32(draw + 8, gc_id);
    put16(draw + 12, 0xfffe); put16(draw + 14, 195); put16(draw + 16, 21); put16(draw + 18, 0xffff);
    put16(draw + 20, 400); put16(draw + 22, 0x8000); put32(draw + 24, 0x10001);
    s.send(draw, sizeof(draw)); s.empty();
    const auto r = s.output.last;
    assert(s.output.paints == 2 && r.x == 0 && r.y == 195 && r.width == 19 && r.height == 5);
    assert(s.output.color == 0xabcdef);
    // An over-budget fill is rejected before the first rectangle is painted.
    u8 many[12 + 31 * 8] = {70, 0, 65};
    put32(many + 4, window_id); put32(many + 8, gc_id);
    for (u32 i = 12; i < sizeof(many); i += 8) put32(many + i + 4, 0xffffffff);
    s.send(many, sizeof(many)); s.error(70, 11); assert(s.output.paints == 2);
    s.op(60, gc_id); s.send(draw, sizeof(draw)); s.error(70, 13);
    s.op(4, window_id); s.read(64);
    assert(!s.output.mapped && s.buffer[0] == 18 && s.buffer[32] == 17);
    s.op(4, window_id); s.error(4, 3);
    s.create(); s.empty();
    std::puts("MWH_X11_HOST resource aliases, clipping, work budget and release PASS");
}

void put_image() {
    scenario s; s.start(); s.create();
    u8 gc[16] = {55, 0, 4};
    put32(gc + 4, gc_id); put32(gc + 8, window_id);
    s.send(gc, sizeof(gc));
    u8 request[16384] = {72, 2};
    put32(request + 4, window_id); put32(request + 8, gc_id);
    request[21] = 24;
    const auto coords = [&](u32 width, u32 height, i32 x, i32 y) {
        put16(request + 12, width); put16(request + 14, height);
        put16(request + 16, u32(x)); put16(request + 18, u32(y));
    };
    const auto size = [&](u32 words) { put16(request + 2, words); };
    const auto reject = [&](u32 words, u8 code) {
        const auto before = s.output.commits;
        size(words); s.send(request, words * 4); s.error(72, code);
        assert(s.output.commits == before && !s.output.uploads);
    };
    coords(3, 2, 10, 20); size(12);
    s.send(request, 48); s.empty(); // Unmapped drawable.
    assert(!s.output.uploads && !s.output.commits);
    reject(11, 16); // Hidden requests are still validated.
    s.map();
    for (u32 words : {2u, 3u, 4u, 5u, 6u, 11u, 13u}) reject(words, 16);
    coords(65535, 65535, -32768, 32767); reject(6, 16);
    // A 32-bit width * height * 4 calculation would wrap to zero.
    coords(32768, 32768, 0, 0); reject(6, 16);
    coords(3, 2, 10, 20);
    put32(request + 4, 0x100); reject(12, 9); put32(request + 4, window_id);
    put32(request + 8, 0); reject(12, 13);
    put32(request + 8, gc_id + 1); reject(12, 13); put32(request + 8, gc_id);
    request[1] = 3; reject(12, 2);
    request[1] = 0; reject(12, 8);
    request[1] = 1; reject(12, 8); request[1] = 2;
    request[20] = 1; reject(12, 8); request[20] = 0;
    request[21] = 32; reject(12, 8); request[21] = 24;
    for (auto pixel : s.output.canvas) assert(pixel == 0xff123456u);
    coords(3, 2, -32768, 32767); size(12);
    s.send(request, 48); s.empty();
    coords(0, 2, 0, 0); size(6); s.send(request, 24); s.empty();
    assert(!s.output.uploads && s.output.commits == 1);

    // Clip two source columns and a row, then cross into the next row
    // using the original five-pixel source stride. Ignore the padding byte.
    coords(5, 3, -2, -1); size(21);
    for (u32 i = 0; i < 15; ++i) put32(request + 24 + 4 * i, (i << 24) | (0x132100u + i));
    s.send(request, 83); s.empty();
    assert(s.output.commits == 1 && !s.output.uploads);
    s.send(request + 83, 1); s.empty();
    assert(s.output.commits == 2 && s.output.uploads == 1);
    for (u32 y = 0; y < 200; ++y)
        for (u32 x = 0; x < 320; ++x)
            assert(s.output.canvas[320 * y + x] ==
                   (x < 3 && y < 2 ? 0xff132107u + 5 * y + x : 0xff123456u));

    // Exactly 16 KiB (4090 pixels) and a queued geometry query in one send.
    coords(409, 10, 317, 198); size(4096);
    for (u32 i = 0; i < 4090; ++i) put32(request + 24 + 4 * i, 0x10c080u + i);
    u8 stream[sizeof(request) + 8]{};
    for (u32 i = 0; i < sizeof(request); ++i) stream[i] = request[i];
    auto* query = stream + sizeof(request);
    query[0] = 14; query[2] = 2; put32(query + 4, window_id);
    assert(s.wire.send(s.screens, stream, sizeof(stream)) == i64(sizeof(stream)));
    s.read(32); assert(s.buffer[0] == 1 && get16(s.buffer + 16) == 320);
    assert(s.output.commits == 3 && s.output.uploads == 2);
    assert(s.output.canvas[199 * 320 + 319] == 0xff10c080u + 409 + 2);
    assert(s.output.canvas[198 * 320 + 316] == 0xff123456u && s.output.canvas[0] == 0xff132107u);
    s.output.live = false;
    s.send(request, sizeof(request));
    assert(!s.wire.receive(s.screens, s.buffer, 1));
    std::puts("MWH_X11_HOST ZPixmap bounds, fragmented writes, clipping, padding and transport failure PASS");
}

void configure_window() {
    scenario s; s.start();
    s.configure(4, {5}); s.error(12, 3);
    s.create();
    // Changes before MapWindow still report geometry, but don't touch the backend.
    s.configure(15, {0xffff8000, 32767, 800, 600});
    s.configured(-32768, 32767, 800, 600, false);
    s.configure(15, {0xfffffffd, 8, 320, 200});
    s.configured(-3, 8, 320, 200, false);
    assert(!s.output.configurations && !s.output.commits);
    s.map();
    s.configure(0, {}); s.empty();
    s.configure(31, {0xfffffffd, 8, 320, 200, 0}); s.empty();
    s.configure(64, {4}); s.empty();
    s.configure(4, {77}, 0x100); s.empty();
    s.configure(4, {77}, gc_id); s.error(12, 3);
    s.configure(3, {17}); s.error(12, 16);
    s.configure(0, {10}); s.error(12, 16);
    s.configure(128, {0}); s.error(12, 2);
    s.configure(5, {19, 0}); s.error(12, 2);
    s.configure(10, {18, 0}); s.error(12, 2);
    s.configure(5, {17, 801}); s.error(12, 11);
    s.configure(10, {28, 601}); s.error(12, 11);
    s.configure(17, {18, 1}); s.error(12, 8);
    s.configure(32, {window_id}); s.error(12, 8);
    s.configure(96, {0x100, 0}); s.error(12, 8);
    s.configure(96, {gc_id, 1}); s.error(12, 3);
    s.configure(64, {5}); s.error(12, 2);
    assert(!s.output.configurations && s.output.commits == 1);
    s.op(14, window_id); s.read(32);
    assert(s.buffer[0] == 1 && coordinate(s.buffer + 12) == -3 && coordinate(s.buffer + 14) == 8 &&
           get16(s.buffer + 16) == 320 && get16(s.buffer + 18) == 200);
    s.output.canvas[7] = 0xff987654;
    s.configure(2, {0xffffffff}); s.configured(-3, -1, 320, 200, false);
    assert(s.output.canvas[7] == 0xff987654 && s.output.commits == 1 && s.output.configurations == 1);
    s.output.pending = true;
    s.output.next.kind = interactium::input_kind::pointer_motion;
    s.output.next.x = 7; s.output.next.y = 8;
    s.read(32);
    assert(s.buffer[0] == 6 && coordinate(s.buffer + 24) == 10 && coordinate(s.buffer + 26) == 9);
    s.configure(13, {33, 159, 99}); s.configured(33, -1, 159, 99, true);
    assert(s.output.canvas[7] == 0xff123456 && s.output.commits == 2 && s.output.configurations == 2);
    u8 change[20] = {2, 0, 5};
    put32(change + 4, window_id); put32(change + 8, 0x802); put32(change + 12, 0x456789);
    put32(change + 16, 1u << 15); // Only Expose.
    s.send(change, sizeof(change)); s.configure(4, {320}); s.read(32);
    assert(s.buffer[0] == 12 && get16(s.buffer + 12) == 320 && get16(s.buffer + 14) == 99);
    put32(change + 16, 0); s.send(change, sizeof(change)); s.configure(8, {200}); s.empty();
    for (auto pixel : s.output.canvas) assert(pixel == 0xff456789u);
    assert(s.output.commits == 4 && s.output.configurations == 4);
    s.output.allow = false;
    s.configure(1, {12}); assert(!s.wire.receive(s.screens, s.buffer, 1));
    s.wire.reset(); s.output = {}; s.start(); s.create(); s.map();
    s.output.live = false;
    s.configure(4, {1}); assert(!s.wire.receive(s.screens, s.buffer, 1));
    std::puts("MWH_X11_HOST ConfigureWindow geometry, delivery, gravity, atomic rejection and transport loss PASS");
}

void events_and_disconnect() {
    scenario s; s.start(); s.create(); s.map();
    auto& e = s.output.next;
    e.kind = interactium::input_kind::key_press; e.code = 30; e.modifiers = 7;
    s.output.pending = true; s.read(32);
    assert(s.buffer[0] == 2 && s.buffer[1] == 38 && get16(s.buffer + 2) == 2);
    assert(get32(s.buffer + 4) == 0xabcde && get32(s.buffer + 8) == 0x100);
    assert(get32(s.buffer + 12) == window_id && get16(s.buffer + 28) == 13 && s.buffer[30]);
    e = {}; e.kind = interactium::input_kind::pointer; e.x = 8; e.y = 11; e.buttons = 7; e.dx = 4;
    s.output.pending = true; s.read(128);
    for (u8 i = 0; i < 3; ++i) {
        auto* event = s.buffer + 32 * i;
        assert(event[0] == 4 && event[1] == i + 1 && get16(event + 28) == (((1u << i) - 1) << 8));
    }
    assert(s.buffer[96] == 6 && get16(s.buffer + 120) == 11 && get16(s.buffer + 122) == 3);
    e = {}; e.kind = interactium::input_kind::resync; s.output.pending = true; s.empty();
    s.output.live = false; assert(!s.wire.receive(s.screens, s.buffer, 1));
    s.wire.reset(); s.output = {}; s.start(); s.op(8, window_id); s.error(8, 3);
    std::puts("MWH_X11_HOST native input, recovery, disconnect and fresh epoch PASS");
}

void modifier_transitions() {
    using interactium::input_kind;
    scenario s; s.start(); s.create(); s.map();
    const auto sample = [&](input_kind kind, u32 code, u32 mods, u32 buttons) {
        auto& e = s.output.next;
        e = {};
        e.kind = kind; e.code = code; e.modifiers = mods; e.buttons = buttons;
        s.output.pending = true;
    };
    const auto key = [&](bool down, u32 raw, u32 native, u8 detail, u32 state) {
        sample(down ? input_kind::key_press : input_kind::key_release, raw, native, 0);
        s.read(32);
        assert(s.buffer[0] == (down ? 2 : 3) && s.buffer[1] == detail && get16(s.buffer + 28) == state);
    };
    key(true, 0x11d, 2, 105, 0);
    key(true, 0x2a, 3, 50, 4);
    key(true, 0x36, 3, 62, 5);
    key(false, 0x2a, 3, 50, 5);
    key(true, 0x14b, 3, 113, 5);
    key(false, 0x14b, 3, 113, 5);
    key(false, 0x36, 2, 62, 5);
    key(false, 0x11d, 0, 105, 4);
    key(true, 0x3a, 8, 66, 0); key(false, 0x3a, 8, 66, 2);
    key(true, 0x138, 12, 108, 2); key(false, 0x138, 8, 108, 10);
    key(true, 0x3a, 0, 66, 2); key(false, 0x3a, 0, 66, 0);
    sample(input_kind::resync, 0, 4, 0); s.empty();
    key(false, 0x38, 0, 64, 8);
    sample(input_kind::key_press, 0x1ff, 0, 0); s.empty();
    const u32 extended[] = {0x11c, 0x11d, 0x135, 0x138, 0x147, 0x148, 0x149, 0x14b,
                            0x14d, 0x14f, 0x150, 0x151, 0x152, 0x153};
    const u8 expected[] = {104, 105, 106, 108, 110, 111, 112, 113, 114, 115, 116, 117, 118, 119};
    for (unsigned i = 0; i < sizeof(expected); ++i) assert(keycode(extended[i]) == expected[i]);
    const auto select_motion = [&](u32 mask) {
        u8 change[16] = {2, 0, 4};
        put32(change + 4, window_id); put32(change + 8, 0x800); put32(change + 12, mask);
        s.send(change, sizeof(change));
    };
    select_motion(1u << 8); // Button1Motion only, no ordinary motion or press events.
    sample(input_kind::pointer_motion, 0, 0, 0); s.empty();
    sample(input_kind::pointer_motion, 0, 0, 2); s.empty();
    sample(input_kind::pointer_motion, 0, 0, 1); s.read(32);
    assert(s.buffer[0] == 6 && get16(s.buffer + 28) == 256);
    sample(input_kind::pointer_motion, 0, 0, 0); s.empty();
    select_motion(1u << 13); // Any held button triggers ButtonMotion.
    sample(input_kind::pointer_motion, 0, 0, 0); s.empty();
    sample(input_kind::pointer_motion, 0, 8, 2); s.read(32);
    assert(s.buffer[0] == 6 && get16(s.buffer + 28) == 1026);
    std::puts("MWH_X11_HOST pre-event modifiers, extended keys and button motion masks PASS");
}

void atom_and_property_requests() {
    scenario s; s.start();
    u8 name[76] = {16, 1, 4, 0, 7, 0, 0, 0, 'W', 'M', '_', 'N', 'A', 'M', 'E'};
    s.send(name, 16); s.read(32); assert(get32(s.buffer + 8) == 39);
    name[10] = 0; // Embedded zeros do not truncate a counted string.
    s.send(name, 16); s.read(32); assert(!get32(s.buffer + 8));
    name[1] = 0;
    s.send(name, 16); s.read(32);
    const auto atom = get32(s.buffer + 8);
    assert(atom == 69);
    s.send(name, 16); s.read(32); assert(get32(s.buffer + 8) == atom);
    s.op(17, atom); s.read(40);
    assert(get32(s.buffer + 4) == 2 && get16(s.buffer + 8) == 7);
    for (u32 i = 0; i < 8; ++i) assert(s.buffer[32 + i] == name[8 + i]);
    s.op(17, 0); s.error(17, 5);
    s.op(17, atom + 1); s.error(17, 5);
    name[1] = 2; s.send(name, 16); s.error(16, 2);
    name[1] = 0; name[4] = 65; name[2] = 19; s.send(name, 76); s.error(16, 11);
    name[4] = 64; name[2] = 18;
    for (u8 i = 1; i < 32; ++i) {
        name[71] = i;
        s.send(name, 72); s.read(32); assert(get32(s.buffer + 8) == atom + i);
    }
    name[71] = 32; s.send(name, 72); s.error(16, 11);
    s.op(17, atom + 31); s.read(96); assert(s.buffer[95] == 31);

    u8 put[24 + 1028] = {18};
    u8 get[24] = {20, 0, 6};
    put32(put + 4, window_id); put32(put + 8, atom); put32(put + 12, 31);
    put32(get + 4, window_id); put32(get + 8, atom); put32(get + 20, 0xffffffffu);
    const auto store = [&](u8 mode, u8 format, u32 size, u8 start) {
        put[1] = mode;
        put[16] = format;
        const u32 bytes = size * (format / 8);
        put16(put + 2, (24 + padded(bytes)) / 4);
        put32(put + 20, size);
        assert(bytes <= sizeof(put) - 24);
        for (u32 i = 0; i < bytes; ++i) put[24 + i] = start + i;
        s.send(put, 24 + padded(bytes));
    };
    store(0, 8, 1, 0); s.error(18, 3);
    s.create();
    put32(put + 12, 0); store(0, 8, 1, 0); s.error(18, 5); put32(put + 12, 31);
    store(3, 8, 1, 0); s.error(18, 2);
    store(0, 24, 1, 0); s.error(18, 2);
    put[16] = 32; put32(put + 20, 0x40000001); s.send(put, 28); s.error(18, 16);
    store(2, 8, 3, 3); store(1, 8, 2, 1); store(2, 8, 2, 6);
    store(2, 16, 1, 0); s.error(18, 8);
    put32(put + 12, 4); store(1, 8, 3, 8); s.error(18, 8); put32(put + 12, 31);
    store(1, 8, 1018, 8); s.error(18, 11);
    get[1] = 1; put32(get + 12, 4);
    s.send(get, 24); s.read(32);
    assert(s.buffer[1] == 8 && !get32(s.buffer + 4) && get32(s.buffer + 8) == 31 &&
           get32(s.buffer + 12) == 7 && !get32(s.buffer + 16));
    put32(get + 12, 31); put32(get + 16, 0x40000000);
    s.send(get, 24); s.error(20, 2);
    put32(get + 16, 0); put32(get + 20, 1);
    s.send(get, 24); s.read(36);
    assert(get32(s.buffer + 12) == 3 && get32(s.buffer + 16) == 4 && get32(s.buffer + 32) == 0x04030201);
    put32(get + 16, 1); s.send(get, 24); s.read(36);
    assert(!get32(s.buffer + 12) && get32(s.buffer + 16) == 3 && get32(s.buffer + 32) == 0x00070605);
    s.send(get, 24); s.read(32); assert(!get32(s.buffer + 8));
    get[1] = 0; put32(get + 12, 0); put32(get + 16, 0); put32(get + 20, 0xffffffffu);
    store(0, 16, 3, 21); s.send(get, 24); s.read(40);
    assert(s.buffer[1] == 16 && get32(s.buffer + 16) == 3 && get32(s.buffer + 36) == 0x1a19);
    store(0, 32, 256, 1); s.send(get, 24);
    assert(s.wire.send(s.screens, get, 24) == -11);
    s.read(1056); assert(s.buffer[1] == 32 && get32(s.buffer + 16) == 256 && s.buffer[1054] == 255);
    s.op(21, 0x100); s.read(32); assert(!get16(s.buffer + 8));
    for (u8 i = 1; i <= 15; ++i) { put32(put + 8, i); store(0, 8, 1, i); }
    put32(put + 8, 16); store(0, 8, 1, 16); s.error(18, 11);
    s.op(21, window_id); s.read(96); assert(get16(s.buffer + 8) == 16 && get32(s.buffer + 92) == 15);
    u8 drop[12] = {19, 0, 3}; put32(drop + 4, window_id); put32(drop + 8, 15);
    s.send(drop, 12); s.send(drop, 12);
    put32(put + 4, 0x100); put32(put + 8, atom); store(2, 8, 1, 9);
    s.map(); s.op(10, window_id); s.read(32);
    s.send(get, 24); s.read(1056); assert(s.buffer[1] == 32);
    s.op(4, window_id); s.read(32); s.create();
    s.send(get, 24); s.read(32); assert(!get32(s.buffer + 8));
    put32(get + 4, 0x100); s.send(get, 24); s.read(36); assert(get32(s.buffer + 32) == 9);
    s.wire.reset(); s.start(); s.send(get, 24); s.error(20, 5);
    s.op(21, 0x100); s.read(32); assert(!get16(s.buffer + 8));
    std::puts("MWH_X11_HOST atom names, property types, bounds, deletion and lifetime PASS");
}

void keyboard_mapping() {
    scenario s; s.start();
    u8 keys[8] = {101, 0, 2, 0, 8, 248};
    const u8 mods[4] = {119, 0, 1};
    s.send(mods, 4);
    assert(s.wire.send(s.screens, keys, 8) == -11);
    s.read(48);
    assert(s.buffer[1] == 2 && get32(s.buffer + 4) == 4);
    assert(get32(s.buffer + 32) == 0x00423e32 && get32(s.buffer + 36) == 0x6c406925);
    s.send(keys, 8);
    assert(s.wire.send(s.screens, mods, 4) == -11);
    s.read(2016);
    assert(s.buffer[1] == 2 && get32(s.buffer + 4) == 496);
    const auto symbol = [&](u8 code, u32 column = 0) {
        return get32(s.buffer + 32 + (code - 8) * 8 + 4 * column);
    };
    assert(!symbol(8) && symbol(24) == 'q' && symbol(24, 1) == 'Q' && symbol(50) == 0xffe1 &&
           symbol(113) == 0xff51 && !symbol(255, 1));
    keys[4] = 7; s.send(keys, 8); s.error(101, 2);
    keys[4] = 9; s.send(keys, 8); s.error(101, 2);
    keys[4] = 255; keys[5] = 1; s.send(keys, 8); s.read(40); s.empty();
    std::puts("MWH_X11_HOST keyboard mapping, modifiers and long-reply backpressure PASS");
}

void north_west_gravity() {
    scenario s; s.start(); s.create(); s.map();
    auto& out = s.output;
    for (u32 i = 0; i < 320 * 200; ++i) out.canvas[i] = i;
    u8 change[20] = {2, 0, 5};
    put32(change + 4, window_id); put32(change + 8, 0x2010);
    put32(change + 12, 1); put32(change + 16, 0x101);
    s.send(change, 20); s.empty();
    put32(change + 12, 2); s.send(change, 20); s.error(2, 2);
    put32(change + 12, 0); put32(change + 16, 0x102); s.send(change, 20); s.error(2, 12);
    s.configure(12, {73, 52}); s.configured(-3, 8, 73, 52, false);
    assert(out.paints == 1 && out.commits == 1);
    for (u32 y = 0; y < 52; ++y)
        for (u32 x = 0; x < 73; ++x) assert(out.canvas[y * 73 + x] == y * 320 + x);
    s.configure(12, {205, 60}); s.read(96); s.empty();
    assert(s.buffer[0] == 22 && s.buffer[32] == 12 && s.buffer[64] == 12);
    assert(get16(s.buffer + 40) == 73 && !get16(s.buffer + 42) && get16(s.buffer + 44) == 132 &&
           get16(s.buffer + 46) == 52 && get16(s.buffer + 48) == 1);
    assert(!get16(s.buffer + 72) && get16(s.buffer + 74) == 52 && get16(s.buffer + 76) == 205 &&
           get16(s.buffer + 78) == 8 && !get16(s.buffer + 80));
    for (u32 y = 0; y < 60; ++y)
        for (u32 x = 0; x < 205; ++x)
            assert(out.canvas[y * 205 + x] == (y < 52 && x < 73 ? y * 320 + x : 0xff123456u));
    put32(change + 16, 0); s.send(change, 20);
    s.configure(12, {11, 19}); s.configured(-3, 8, 11, 19, true);
    assert(out.canvas[0] == 0xff123456u);
    std::puts("MWH_X11_HOST default colormap, NorthWest intersection and split exposure PASS");
}

void client_messages() {
    scenario s; s.start();
    constexpr u32 second = window_id + 2;
    s.create(window_id, 0); s.create(second, 1);
    u8 request[44] = {25, 0, 11};
    put32(request + 4, window_id);
    request[12] = 33;
    put16(request + 14, 0xffff);
    put32(request + 16, second); // Payload deliberately differs from destination.
    put32(request + 20, 39);
    for (u8 i = 24; i < 44; ++i) request[i] = u8(0xff - i);
    u32 sequence = 2;
    for (u8 format : {8, 16, 32}) {
        request[13] = format;
        s.send(request, 44); s.read(32);
        assert(s.buffer[0] == 161 && s.buffer[1] == format && get16(s.buffer + 2) == ++sequence);
        for (u32 i = 4; i < 32; ++i) assert(s.buffer[i] == request[i + 12]);
    }
    request[1] = 1; put32(request + 8, 1); s.send(request, 44); s.empty();
    put32(request + 4, second); s.send(request, 44); s.read(32);
    assert(s.buffer[0] == 161 && get16(s.buffer + 2) == 7);
    put32(request + 4, 0x100); s.send(request, 44); s.empty();
    put32(request + 4, gc_id); s.send(request, 44); s.error(25, 3);
    put32(request + 4, second); request[1] = 2; s.send(request, 44); s.error(25, 2);
    request[1] = 0; put32(request + 8, 1u << 25); s.send(request, 44); s.error(25, 2);
    put32(request + 8, 0); request[13] = 12; s.send(request, 44); s.error(25, 2);
    request[13] = 8; request[12] = 2; s.send(request, 44); s.error(25, 2);
    s.op(4, second); request[12] = 33; s.send(request, 44); s.error(25, 3);
    s.empty();
    std::puts("MWH_X11_HOST private ClientMessage formats, masks and destination PASS");
}

void close_protocol() {
    using interactium::input_kind;
    scenario s; s.start();
    constexpr u32 second = window_id + 2;
    s.create(window_id, 12); s.create(second, 0);
    s.op(8, window_id); s.op(8, second); s.empty();
    const auto close = [&](u32 index) {
        auto& target = s.screens[index];
        target.next = {};
        target.next.kind = input_kind::close;
        target.pending = true;
    };
    close(0); s.empty();
    const auto intern = [&](const char* name, u32 size) {
        u8 req[24] = {16};
        const auto length = 8 + padded(size);
        put16(req + 2, length / 4); put16(req + 4, size);
        for (u32 i = 0; i < size; ++i) req[8 + i] = u8(name[i]);
        s.send(req, length); s.read(32);
        return get32(s.buffer + 8);
    };
    const auto protocols = intern("WM_PROTOCOLS", 12);
    const auto remove = intern("WM_DELETE_WINDOW", 16);
    assert(protocols == 69 && remove == 70);
    u8 prop[36] = {18, 0, 9};
    put32(prop + 4, window_id); put32(prop + 8, protocols);
    put32(prop + 12, 6); prop[16] = 32; put32(prop + 20, 3);
    put32(prop + 24, 39); put32(prop + 28, remove); put32(prop + 32, remove);
    s.send(prop, 36); close(0); s.empty();
    put32(prop + 12, 4); prop[16] = 8; put32(prop + 20, 12);
    s.send(prop, 36); close(0); s.empty();
    prop[16] = 32; put32(prop + 20, 3); s.send(prop, 36);
    close(1); s.empty();
    s.output.pending = true; s.output.next.kind = input_kind::pointer; s.output.next.buttons = 1;
    s.read(32); assert(s.buffer[0] == 4);
    close(0); s.read(32);
    assert(s.buffer[0] == 161 && s.buffer[1] == 32 && get16(s.buffer + 2) == 9);
    assert(get32(s.buffer + 4) == window_id && get32(s.buffer + 8) == protocols);
    assert(get32(s.buffer + 12) == remove && get32(s.buffer + 16) == 0xabcde);
    for (u32 i = 20; i < 32; ++i) assert(!s.buffer[i]);
    s.empty();
    assert(s.output.mapped && s.screens[1].mapped);
    s.output.pending = true; s.output.next.kind = input_kind::pointer;
    s.read(32); assert(s.buffer[0] == 5);
    prop[0] = 19; prop[2] = 3; s.send(prop, 12); close(0); s.empty();
    std::puts("MWH_X11_HOST per-window WM_DELETE_WINDOW and held button preservation PASS");
}

void paired_windows() {
    using interactium::input_kind;
    constexpr u32 a = window_id, b = a + 2, root = 0x100, mask = 0x22804f;
    scenario s; s.start();
    auto& first = s.screens[0];
    auto& second = s.screens[1];
    const auto event = [&](u8 type, u32 id, u32 offset = 4) {
        s.read(32);
        assert(s.buffer[0] == type && get32(s.buffer + offset) == id);
    };
    const auto tree = [&](std::initializer_list<u32> order) {
        s.op(15, root); s.read(32 + u32(order.size()) * 4);
        assert(s.buffer[0] == 1 && get32(s.buffer + 4) == order.size());
        assert(get32(s.buffer + 8) == root && !get32(s.buffer + 12));
        assert(get16(s.buffer + 16) == order.size());
        u32 offset = 32;
        for (u32 id : order) { assert(get32(s.buffer + offset) == id); offset += 4; }
    };
    const auto name = [&](u32 id, u8 value, bool change) {
        u8 request[28] = {18, 0, 7};
        put32(request + 4, id); put32(request + 8, 39); put32(request + 12, 31);
        request[16] = 8; request[20] = 1; request[24] = value;
        if (change) s.send(request, sizeof(request));
        request[0] = 20; request[2] = 6; request[16] = 0;
        s.send(request, 24); s.read(value ? 36 : 32);
        assert(s.buffer[0] == 1 && s.buffer[1] == (value ? 8 : 0));
        assert(get32(s.buffer + 8) == (value ? 31u : 0u));
        assert(get32(s.buffer + 16) == (value ? 1u : 0u));
        if (value) assert(s.buffer[32] == value);
    };
    const u8 fence[4] = {43, 0, 1};
    tree({});
    s.create(a, mask); s.create(b, mask, 0x335577);
    s.create(b + 1); s.error(1, 11);
    tree({a, b});
    s.op(15, b); event(1, root, 8);
    assert(get32(s.buffer + 12) == root && !get16(s.buffer + 16));
    s.op(15, b + 1); s.error(15, 3);
    name(a, 'A', true); name(b, 'B', true); name(a, 'A', false);
    s.op(8, a); event(19, a); event(12, a); event(9, a);
    assert(!s.buffer[1]);
    second.allow = false;
    s.op(8, b); s.error(8, 11);
    assert(first.mapped && first.commits == 1 && !second.mapped);
    first.focused = false; second.allow = true;
    s.op(8, b); event(19, b); event(12, b); event(10, a); event(9, b);
    assert(s.buffer[1] == 3);
    s.send(fence, 4); event(1, b, 8); tree({a, b});

    s.configure(97, {88, a, 0}, b); s.error(12, 8);
    s.configure(96, {b + 1, 0}, b); s.error(12, 3);
    s.configure(64, {0}, b); s.error(12, 8);
    assert(!first.configurations && !second.configurations);
    s.configure(3, {88, 54}, b); event(22, b);
    assert(get32(s.buffer + 12) == a && first.geometry.x == -3 && second.geometry.x == 88);
    u8 gc[20] = {55, 0, 5};
    put32(gc + 4, b); put32(gc + 8, a); put32(gc + 12, 4); put32(gc + 16, 0x556677);
    s.send(gc, sizeof(gc)); s.error(55, 14);
    put32(gc + 4, gc_id); s.send(gc, sizeof(gc));
    u8 draw[20] = {70, 0, 5};
    put32(draw + 4, b); put32(draw + 8, gc_id); put32(draw + 16, 0x10001);
    s.send(draw, sizeof(draw)); s.empty();
    assert(first.canvas[0] == 0xff123456 && second.canvas[0] == 0xff556677);
    u8 image[28] = {72, 2, 7};
    put32(image + 4, a); put32(image + 8, gc_id); put32(image + 12, 0x10001);
    image[21] = 24; put32(image + 24, 0xaabbcc);
    s.send(image, sizeof(image)); s.empty();
    assert(first.canvas[0] == 0xffaabbcc && second.canvas[0] == 0xff556677);

    // A captured key release stays with its owner across a focus transition.
    second.next.kind = input_kind::key_release; second.next.code = 30;
    second.next.input_sequence = 7;
    first.next.kind = input_kind::pointer; first.next.buttons = 1;
    first.next.input_sequence = 8;
    first.focused = true; second.focused = false;
    first.pending = second.pending = true;
    event(10, b); event(9, a); event(3, b, 12); event(4, a, 12);
    assert(!get16(s.buffer + 28));
    second.next = {}; second.next.kind = input_kind::pointer;
    second.pending = true; s.empty();
    first.next.buttons = 0; first.pending = true; event(5, a, 12);
    assert(get16(s.buffer + 28) == 256);
    tree({b, a});

    // Fill the queue up to the final legal sampling request. Two pointer
    // packets can expand to eight records in addition to two focus events.
    for (u32 i = 0; i < 52; ++i) s.send(fence, 4);
    first.next.buttons = second.next.buttons = 7;
    first.next.dx = second.next.dx = 1;
    first.next.input_sequence = 9; second.next.input_sequence = 10;
    first.focused = false; second.focused = true;
    first.pending = second.pending = true;
    s.send(fence, 4); assert(s.wire.send(s.screens, fence, 4) == -11);
    for (u32 i = 0; i < 52; ++i) event(1, a, 8);
    event(10, a); event(9, b);
    for (u32 id : {a, b}) {
        for (u32 i = 1; i <= 3; ++i) { event(4, id, 12); assert(s.buffer[1] == i); }
        event(6, id, 12);
    }
    event(1, b, 8);
    first.focused = true;
    s.op(10, b); event(18, b); event(10, b); event(9, a);
    assert(!second.mapped && first.mapped);
    name(b, 'B', false);
    s.op(4, b); event(17, b); tree({a}); name(a, 'A', false);
    s.op(14, b); s.error(14, 9); s.op(21, b); s.error(21, 3);
    s.create(b, mask, 0x997755); name(b, 0, false);
    first.focused = false;
    s.op(8, b); event(19, b); event(12, b); event(10, a); event(9, b);
    assert(second.canvas[0] == 0xff997755 && first.canvas[0] == 0xffaabbcc);
    s.op(4, a); event(18, a); event(17, a); tree({b});
    s.op(4, b); event(18, b); event(10, b); event(17, b); tree({});
    s.send(fence, 4); event(1, root, 8); s.empty();
    std::puts("MWH_X11_HOST paired XIDs, drawing, activation, captured release, queue budget and reuse PASS");
}

void lengths_and_backpressure() {
    scenario s;
    for (unsigned i = 0; i < 4; ++i) {
        u8 hello[12] = {'l', 0, 11};
        ++hello[i == 0 ? 0 : i == 1 ? 2 : i == 2 ? 6 : 8];
        s.send(hello, sizeof(hello)); assert(!s.wire.receive(s.screens, s.buffer, 1)); s.wire.reset();
    }
    for (u32 length : {0u, 4097u, 65535u}) {
        s.start();
        u8 request[4] = {127}; put16(request + 2, length);
        s.send(request, 4); assert(!s.wire.receive(s.screens, s.buffer, 1)); s.wire.reset();
    }
    s.start();
    for (u8 opcode : {1, 2, 4, 8, 10, 12, 14, 15, 16, 17, 18, 19, 20, 21, 25, 55, 56, 60, 61, 70, 72, 98, 101}) {
        u8 short_request[4] = {opcode, 0, 1};
        s.send(short_request, 4); s.error(opcode, 16);
    }
    u8 unknown[4] = {253, 0, 1}; s.send(unknown, 4); s.error(253, 1);
    u8 burst[4 * 96]{};
    for (u32 i = 0; i < sizeof(burst); i += 4) { burst[i] = 43; burst[i + 2] = 1; }
    const auto seen = s.wire.send(s.screens, burst, sizeof(burst));
    assert(seen > 0 && seen < i64(sizeof(burst)) && !(seen % 4));
    assert(s.wire.send(s.screens, burst + seen, 4) == -11);
    const u32 bytes = u32(seen);
    assert(s.wire.receive(s.screens, s.buffer, sizeof(s.buffer)) == i64(bytes * 8));
    assert(s.wire.send(s.screens, burst + bytes, sizeof(burst) - bytes) == i64(sizeof(burst) - bytes));
    s.read(u32(sizeof(burst) - bytes) * 8);
    assert(get16(s.buffer + (sizeof(burst) - bytes) * 8 - 30) == 120);
    s.empty();
    std::puts("MWH_X11_HOST handshake, fragments, malformed frames and bounded replies PASS");
}
}

int main() {
    resources_and_clipping();
    put_image();
    configure_window();
    events_and_disconnect();
    modifier_transitions();
    atom_and_property_requests();
    keyboard_mapping();
    north_west_gravity();
    client_messages();
    close_protocol();
    paired_windows();
    lengths_and_backpressure();
}
