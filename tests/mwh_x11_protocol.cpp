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
    bool mapped = false, allow = true, pending = false, live = true;
    u32 commits = 0, paints = 0, color = 0;
    rect last{};
    u32 canvas[320 * 200]{};
    u32 uploads = 0;
    void image(rect r, const u8* first, u32 pitch) {
        assert(mapped && r.width && r.height && r.x + r.width <= 320 && r.y + r.height <= 200);
        assert(pitch >= 4 * r.width);
        copy_z_pixmap(canvas, 320, r, first, pitch);
        last = r;
        ++uploads;
    }
    interactium::input_payload next{};
    bool create(const window& win) {
        assert(!mapped && win.x == -3 && win.y == 8 && win.width == 320 && win.height == 200);
        return mapped = allow;
    }
    bool destroy() { assert(mapped); mapped = false; return true; }
    void paint(rect r, u32 pixel) {
        assert(mapped && r.width && r.height && r.x + r.width <= 320 && r.y + r.height <= 200);
        for (u32 y = r.y; y < r.y + r.height; ++y)
            for (u32 x = r.x; x < r.x + r.width; ++x)
                canvas[320 * y + x] = pixel | 0xff000000u;
        last = r; color = pixel; ++paints;
    }
    bool present() { ++commits; return live; }
    i64 poll(interactium::input_payload& e, u32& time) {
        assert(mapped);
        if (!live) return -5;
        if (!pending) return -11;
        pending = false; e = next; time = 0xabcde;
        return 0;
    }
};

struct scenario {
    connection<software_surface> wire;
    software_surface output;
    u8 buffer[4096]{};
    void send(const u8* p, u32 n) {
        for (u32 i = 0; i < n; ++i) assert(wire.send(output, p + i, 1) == 1);
    }
    void read(u32 n) {
        for (u32 i = 0; i < n; ++i) assert(wire.receive(output, buffer + i, 1) == 1);
    }
    void empty() { assert(wire.receive(output, buffer, sizeof(buffer)) == -11); }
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
    void create() {
        u8 request[40] = {1, 24, 10};
        put32(request + 4, window_id); put32(request + 8, 0x100);
        put16(request + 12, 0xfffd); put16(request + 14, 8);
        put16(request + 16, 320); put16(request + 18, 200);
        put16(request + 22, 1); put32(request + 24, 0x102);
        put32(request + 28, 0x802); put32(request + 32, 0x123456); put32(request + 36, 0x2804f);
        send(request, sizeof(request));
    }
    void map() {
        op(8, window_id); read(64);
        assert(buffer[0] == 19 && get32(buffer + 8) == window_id && buffer[32] == 12);
        assert(get16(buffer + 44) == 320 && get16(buffer + 46) == 200 && output.color == 0x123456);
        assert(output.mapped && output.commits == 1);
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
    assert(s.wire.send(s.output, stream, sizeof(stream)) == i64(sizeof(stream)));
    s.read(32); assert(s.buffer[0] == 1 && get16(s.buffer + 16) == 320);
    assert(s.output.commits == 3 && s.output.uploads == 2);
    assert(s.output.canvas[199 * 320 + 319] == 0xff10c080u + 409 + 2);
    assert(s.output.canvas[198 * 320 + 316] == 0xff123456u && s.output.canvas[0] == 0xff132107u);
    s.output.live = false;
    s.send(request, sizeof(request));
    assert(!s.wire.receive(s.output, s.buffer, 1));
    std::puts("MWH_X11_HOST ZPixmap bounds, fragmented writes, clipping, padding and transport failure PASS");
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
    s.output.live = false; assert(!s.wire.receive(s.output, s.buffer, 1));
    s.wire.reset(); s.output = {}; s.start(); s.op(8, window_id); s.error(8, 3);
    std::puts("MWH_X11_HOST native input, recovery, disconnect and fresh epoch PASS");
}

void lengths_and_backpressure() {
    scenario s;
    for (unsigned i = 0; i < 4; ++i) {
        u8 hello[12] = {'l', 0, 11};
        ++hello[i == 0 ? 0 : i == 1 ? 2 : i == 2 ? 6 : 8];
        s.send(hello, sizeof(hello)); assert(!s.wire.receive(s.output, s.buffer, 1)); s.wire.reset();
    }
    for (u32 length : {0u, 4097u, 65535u}) {
        s.start();
        u8 request[4] = {127}; put16(request + 2, length);
        s.send(request, 4); assert(!s.wire.receive(s.output, s.buffer, 1)); s.wire.reset();
    }
    s.start();
    for (u8 opcode : {1, 2, 4, 8, 10, 14, 55, 56, 60, 61, 70, 72, 98}) {
        u8 short_request[4] = {opcode, 0, 1};
        s.send(short_request, 4); s.error(opcode, 16);
    }
    u8 unknown[4] = {253, 0, 1}; s.send(unknown, 4); s.error(253, 1);
    u8 burst[4 * 96]{};
    for (u32 i = 0; i < sizeof(burst); i += 4) { burst[i] = 43; burst[i + 2] = 1; }
    const auto seen = s.wire.send(s.output, burst, sizeof(burst));
    assert(seen > 0 && seen < i64(sizeof(burst)) && !(seen % 4));
    assert(s.wire.send(s.output, burst + seen, 4) == -11);
    const u32 bytes = u32(seen);
    assert(s.wire.receive(s.output, s.buffer, sizeof(s.buffer)) == i64(bytes * 8));
    assert(s.wire.send(s.output, burst + bytes, sizeof(burst) - bytes) == i64(sizeof(burst) - bytes));
    s.read(u32(sizeof(burst) - bytes) * 8);
    assert(get16(s.buffer + (sizeof(burst) - bytes) * 8 - 30) == 110);
    s.empty();
    std::puts("MWH_X11_HOST handshake, fragments, malformed frames and bounded replies PASS");
}
}

int main() {
    resources_and_clipping();
    put_image();
    events_and_disconnect();
    lengths_and_backpressure();
}
