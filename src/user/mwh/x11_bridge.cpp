// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include "x11_bridge.hpp"
#include "x11_protocol.hpp"
#include <xos/interactium_client.hpp>

namespace xos::mwh::x11_bridge {
namespace {
using namespace interactium;

u64 deadline() {
    const i64 now = sdk::syscall(sys_clock_monotonic);
    return now < 0 ? 0 : u64(now) + 5000000000ull;
}

// Only the native broker holds the desktop admission and the channel. The
// Linux client supplies XIDs and pixels, never a service PID or session token.
client* session = nullptr;
u64 service = 0;

struct surface {
    u64 object = 0, serial = 0;
    u32 width = 0, height = 0;
    u32 pixels[800 * 600]{};
    x11::rect dirty{};

    bool create(const x11::window& win) {
        const create_window_payload geometry{win.x, win.y, win.width, win.height, window_role::normal, 0, 0};
        if (session->create(geometry, object, deadline())) return false;
        width = win.width;
        height = win.height;
        dirty = {};
        return true;
    }
    bool destroy() {
        const auto result = session->status(message_type::destroy_window, object, nullptr, 0, deadline());
        object = 0;
        return result == 0;
    }
    bool configure(const x11::window& win) {
        const configure_payload change{++serial, win.x, win.y, win.width, win.height, flag_visible, 0};
        if (session->configure(object, change, deadline())) return false;
        x11::align_pixels(pixels, width, height, win);
        width = win.width;
        height = win.height;
        dirty = {};
        return true;
    }
    void paint(x11::rect r, u32 color) {
        for (u32 y = r.y; y < r.y + r.height; ++y)
            for (u32 x = r.x; x < r.x + r.width; ++x)
                pixels[y * width + x] = color | 0xff000000u;
        mark_dirty(r);
    }
    void image(x11::rect r, const u8* first, u32 pitch) {
        x11::copy_z_pixmap(pixels, width, r, first, pitch);
        mark_dirty(r);
    }
    void mark_dirty(x11::rect r) {
        if (!dirty.width) { dirty = r; return; }
        const u32 right = dirty.x + dirty.width, bottom = dirty.y + dirty.height;
        if (r.x < dirty.x) dirty.x = r.x;
        if (r.y < dirty.y) dirty.y = r.y;
        dirty.width = (right > r.x + r.width ? right : r.x + r.width) - dirty.x;
        dirty.height = (bottom > r.y + r.height ? bottom : r.y + r.height) - dirty.y;
    }
    bool present() {
        if (!dirty.width) return true;
        const u64 until = deadline();
        const frame_payload frame{++serial, width, height, width * 4,
                                  pixel_format::argb8888_premultiplied, u64(width) * height * 4};
        if (session->begin(object, frame, until)) return false;
        // Copied tiles are tightly packed even for a narrow dirty region.
        // source_offset still describes the original, full-width frame.
        u32 packed[1000];
        const u32 rows = 1000 / dirty.width;
        const u32 end = dirty.y + dirty.height;
        for (u32 y = dirty.y; y < end; y += rows) {
            const u32 count = end - y < rows ? end - y : rows;
            const u32 offset = y * width + dirty.x;
            for (u32 row = 0; row < count; ++row)
                for (u32 col = 0; col < dirty.width; ++col)
                    packed[row * dirty.width + col] = pixels[offset + row * width + col];
            const tile_payload tile{serial, dirty.x, y, dirty.width, count, offset * 4,
                                    count * dirty.width * 4, 0};
            if (session->tile(object, tile, packed, tile.source_length, until)) return false;
        }
        if (session->commit(object, serial, until)) return false;
        dirty = {};
        return true;
    }
    i64 poll(input_payload& event, u32& time, bool& focused) {
        input_state_reply state{};
        if (session->input_state(object, state, deadline())) return -5;
        focused = (state.flags & input_focused) != 0;
        if (!(state.flags & input_present)) return -11;
        event = state.event;
        const i64 now = sdk::syscall(sys_clock_monotonic);
        if (now < 0) return -5;
        time = u32(u64(now) / 1000000);
        return 0;
    }
};

surface screens[x11::window_limit];
x11::connection<surface> protocol;
} // namespace

void bind(interactium::client& client, u64 pid) {
    session = &client;
    service = pid;
}

i64 open() {
    if (!session || !service || session->session()) return -111;
    if (session->open(service, deadline(), interactium::capability_input_state | interactium::capability_close_event)) {
        session->close();
        return -111;
    }
    protocol.reset();
    return 0;
}

i64 send(const u8* data, u32 bytes) { return protocol.send(screens, data, bytes); }
i64 receive(u8* data, u32 capacity) { return protocol.receive(screens, data, capacity); }

void close() {
    if (!session) return;
    if (session->session())
        (void)session->status(interactium::message_type::disconnect, 0, nullptr, 0, deadline());
    session->close();
    for (auto& screen : screens) {
        screen.object = screen.serial = 0;
        screen.width = screen.height = 0;
        screen.dirty = {};
    }
    protocol.reset();
}
} // namespace xos::mwh::x11_bridge
