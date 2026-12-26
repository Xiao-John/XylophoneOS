// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include <cassert>
#include <cstdio>
#include <cstring>
#include "../src/user/interactium/dispatcher.hpp"
#include "../src/user/interactium/service_loop.hpp"
using namespace xos;
using namespace xos::interactium;

static surface_pool surfaces;
static u32 full[800 * 600], damaged[800 * 600];
static unsigned checks;
static void check(bool ok) { assert(ok); ++checks; }

struct peer {
    protocol_dispatcher dispatcher;
    u64 sequence = 0;
    wire_header response{};
    explicit peer(service& model, u64 owner) : dispatcher(model, owner) {
        const hello_payload hello{1, 0, 800, 600};
        check(call(message_type::hello, 0, &hello, sizeof(hello)) == 0);
    }
    i64 call(message_type type, u64 object, const void* body = nullptr, u32 bytes = 0,
             u32 flags = 0) {
        u8 request[4096]{}, reply[4096]{}; u32 size = 0;
        const wire_header header{1, u32(sizeof(wire_header)) + bytes, type, flags, ++sequence,
                                  dispatcher.session().value, object, bytes, 0};
        std::memcpy(request, &header, sizeof(header));
        if (bytes) std::memcpy(request + sizeof(header), body, bytes);
        const auto result = dispatcher.dispatch(request, header.size, reply, sizeof(reply), size);
        if (result) return result;
        check(size >= sizeof(wire_header));
        std::memcpy(&response, reply, sizeof(response));
        if (response.type != message_type::ack) return 0;
        status_payload status{}; std::memcpy(&status, reply + sizeof(response), sizeof(status));
        return status.result;
    }
    u64 create(i32 x, i32 y, u32 width, u32 height) {
        const create_window_payload create{x, y, width, height, window_role::normal, 0, 0};
        check(call(message_type::create_window, 0, &create, sizeof(create)) == 0);
        return response.object;
    }
    i64 tile(u64 object, u64 serial, u32 width, dirty_rect area, u32 color) {
        u8 body[4096]{};
        const tile_payload tile{serial, area.x, area.y, area.width, area.height,
                                 (area.y * width + area.x) * 4, area.width * area.height * 4, 0};
        assert(tile.source_length <= 4000);
        std::memcpy(body, &tile, sizeof(tile));
        for (u32 i = 0; i < area.width * area.height; ++i)
            std::memcpy(body + sizeof(tile) + i * 4, &color, 4);
        return call(message_type::write_tile, object, body, u32(sizeof(tile)) + tile.source_length);
    }
    i64 begin(u64 object, u64 serial, u32 width, u32 height) {
        const frame_payload frame{serial, width, height, width * 4,
                                  pixel_format::argb8888_premultiplied, u64(width) * height * 4};
        return call(message_type::begin_frame, object, &frame, sizeof(frame));
    }
    i64 commit(u64 object, u64 serial) {
        const commit_payload commit{serial, 0, 0};
        return call(message_type::commit_frame, object, &commit, sizeof(commit));
    }
};

static void compare(service& model) {
    dirty_rect region{};
    if (model.take_damage(region))
        check(model.compose_region(damaged, 800, 600, 0xff273342, region));
    check(model.compose(full, 800, 600, 0xff273342));
    check(std::memcmp(full, damaged, sizeof(full)) == 0);
}

static void check_session_staging() {
    service model(surfaces);
    peer a(model, 100), b(model, 200);
    const u64 first = a.create(0, 0, 8, 3), second = a.create(10, 0, 6, 2);
    const u64 other = b.create(20, 0, 8, 3);
    const u32 red = 0xffd02010, blue = 0xff1020d0, green = 0xff20d010;
    const u32 background = 0x00101820;
    // Both sessions stage the same row independently. No copy of row zero.
    surfaces.staging[0].pixels[0] = red;
    check(a.begin(first, 1, 8, 3) == 0);
    check(a.begin(second, 1, 6, 2) == -1);
    check(a.tile(first, 1, 8, {0, 1, 2, 1}, red) == 0);
    check(b.begin(other, 1, 8, 3) == 0);
    check(b.tile(other, 1, 8, {0, 1, 8, 1}, blue) == 0);
    check(a.tile(first, 1, 8, {6, 1, 2, 1}, green) == 0);
    check(b.commit(other, 1) == 0);
    check(model.compose(full, 800, 600, 0));
    check(full[800] == background && full[820] == (blue & 0xffffff));
    check(a.commit(first, 1) == 0);
    check(surfaces.staging[0].pixels[0] == red);
    check(model.compose(full, 800, 600, 0));
    check(full[0] == background && full[800] == (red & 0xffffff) &&
          full[803] == background && full[807] == (green & 0xffffff));

    // A cancelled row must not leak into a smaller sibling or a later empty frame.
    check(a.begin(first, 2, 8, 3) == 0);
    check(a.tile(first, 2, 8, {0, 1, 8, 2}, blue) == 0);
    check(a.call(message_type::cancel_frame, first) == 0);
    check(a.begin(second, 1, 6, 2) == 0);
    check(a.tile(second, 1, 6, {3, 1, 1, 1}, red) == 0);
    check(a.commit(second, 1) == 0);
    check(a.begin(first, 3, 8, 3) == 0 && a.commit(first, 3) == 0);
    check(model.compose(full, 800, 600, 0));
    check(full[810] == background && full[813] == (red & 0xffffff));
    check(full[800] == (red & 0xffffff) && full[1600] == background);

    // Reusing a disconnected slot cannot expose the abandoned staging data.
    check(a.begin(first, 4, 8, 3) == 0);
    check(a.tile(first, 4, 8, {0, 0, 8, 3}, green) == 0);
    a.dispatcher.transport_closed();
    peer next(model, 300);
    const auto replacement = next.create(0, 0, 8, 3);
    check(next.begin(replacement, 1, 8, 3) == 0);
    check(next.tile(replacement, 1, 8, {7, 2, 1, 1}, blue) == 0);
    check(next.commit(replacement, 1) == 0);
    check(model.compose(full, 800, 600, 0));
    check(full[0] == background && full[1600] == background && full[1607] == (blue & 0xffffff));
    next.dispatcher.transport_closed();
    b.dispatcher.transport_closed();
}

static void check_resource_observation() {
    service model(surfaces);
    const auto idle = model.observe_resources();
    check(idle.sessions.used == 0 && idle.sessions.limit == max_sessions);
    check(idle.windows.used == 0 && idle.windows.limit == window_table_capacity);
    check(idle.windows_per_session == max_windows_per_session);
    check(idle.drawable_surfaces.used == 0 && idle.drawable_surfaces.limit == surface_capacity);
    check(idle.input_queue.used == 0 && idle.input_queue.limit == display_event_capacity);
    check(idle.pending_input_loss == 0 && idle.input_queue_evictions == 0);

    peer a(model, 100), b(model, 200), c(model, 300), d(model, 400);
    check(model.observe_resources().sessions.used == max_sessions);
    check(!model.connect(500).value && !model.connect(100).value && !model.connect(0).value);
    check(model.observe_resources().session_capacity_denials == 1);

    u64 first = 0;
    for (u32 i = 0; i < single_session_surface_limit; ++i) {
        const u64 id = a.create(static_cast<i32>(i * 20), 0, 10, 10);
        if (i == 0) first = id;
    }
    auto saturated = model.observe_resources();
    check(saturated.windows.used == single_session_surface_limit);
    check(saturated.drawable_surfaces.used == single_session_surface_limit);
    const create_window_payload draw{200, 0, 10, 10, window_role::normal, 0, 0};
    check(a.call(message_type::create_window, 0, &draw, sizeof(draw)) ==
          static_cast<i32>(dispatch_result::resources));
    (void)b.create(200, 0, 10, 10);
    (void)c.create(300, 0, 10, 10);
    (void)d.create(400, 0, 10, 10);
    check(b.call(message_type::create_window, 0, &draw, sizeof(draw)) ==
          static_cast<i32>(dispatch_result::resources));
    auto invalid = draw;
    invalid.width = 0;
    check(b.call(message_type::create_window, 0, &invalid, sizeof(invalid)) ==
          static_cast<i32>(dispatch_result::resources));
    saturated = model.observe_resources();
    check(saturated.window_capacity_denials == 0 && saturated.surface_capacity_denials == 2);
    check(saturated.windows.used == surface_capacity &&
          saturated.drawable_surfaces.used == surface_capacity);

    check(b.call(message_type::destroy_window, first) == static_cast<i32>(dispatch_result::denied));
    check(model.observe_resources().drawable_surfaces.used == surface_capacity);
    check(a.call(message_type::destroy_window, first) == 0);
    check(model.observe_resources().drawable_surfaces.used == surface_capacity - 1);
    const auto replacement = b.create(220, 0, 10, 10);
    check(model.observe_resources().drawable_surfaces.used == surface_capacity);

    display_event event{};
    event.kind = 3; event.x = 225; event.y = 5; event.buttons = 1;
    check(model.queue_input(event));
    input_payload input{};
    check(model.take_input(b.dispatcher.session(), {replacement}, input));
    check(model.get_window({replacement})->focused);
    event.kind = 1;
    event.code = 30;
    for (u32 i = 0; i < display_event_capacity + 3; ++i) {
        event.sequence = i + 1;
        check(model.queue_input(event));
    }
    saturated = model.observe_resources();
    check(saturated.input_queue.used == display_event_capacity);
    check(saturated.input_queue_evictions == 3 && saturated.pending_input_loss == 3);
    check(a.call(message_type::input, replacement) == static_cast<i32>(dispatch_result::denied));
    check(model.observe_resources().input_queue.used == display_event_capacity);
    check(model.take_input(b.dispatcher.session(), {replacement}, input));
    check(model.observe_resources().input_queue.used == display_event_capacity - 1);
    check(model.take_input(b.dispatcher.session(), {replacement}, input));
    check(model.observe_resources().pending_input_loss == 0);
    check(model.observe_resources().input_queue_evictions == 3);

    b.dispatcher.transport_closed();
    const auto recovered = model.observe_resources();
    check(recovered.input_queue.used == 0 && recovered.pending_input_loss == 0);
    check(recovered.sessions.used == max_sessions - 1 && recovered.windows.used == surface_capacity - 2);
    check(recovered.drawable_surfaces.used == surface_capacity - 2);
    check(recovered.surface_capacity_denials == 2 && recovered.input_queue_evictions == 3);
    a.dispatcher.transport_closed();
    c.dispatcher.transport_closed();
    d.dispatcher.transport_closed();
    const auto empty = model.observe_resources();
    check(empty.sessions.used == 0 && empty.windows.used == 0 && empty.drawable_surfaces.used == 0);
}

int main() {
    check_session_staging();
    check_resource_observation();
    service model(surfaces);
    model.invalidate(0, 0, 800, 600);
    compare(model);
    peer a(model, 100), b(model, 200);
    const u64 one = a.create(40, 60, 40, 20), two = b.create(60, 70, 40, 20);
    compare(model);
    check(a.begin(one, 1, 40, 20) == 0);
    check(a.tile(one, 1, 40, {0, 0, 40, 20}, 0xff2860c0) == 0);
    // A partially copied frame is never exposed.
    compare(model);
    check(a.commit(one, 1) == 0);
    compare(model);
    check(b.begin(two, 1, 40, 20) == 0);
    check(b.tile(two, 1, 40, {0, 0, 40, 20}, 0x80402010) == 0);
    check(b.commit(two, 1) == 0);
    compare(model);
    check(full[75 * 800 + 65] == 0x00545070);
    check(a.begin(one, 2, 40, 20) == 0);
    check(a.tile(one, 2, 40, {5, 5, 4, 3}, 0xff20c070) == 0);
    check(a.commit(one, 2) == 0);
    dirty_rect area{};
    check(model.take_damage(area) && area.x == 45 && area.y == 65 && area.width == 4 && area.height == 3);
    check(model.compose_region(damaged, 800, 600, 0xff273342, area));
    compare(model);
    check(a.begin(one, 2, 40, 20) == -1);
    check(a.begin(one, 3, 39, 20) == -1);
    check(a.begin(one, 3, 40, 20) == 0);
    check(a.tile(one, 3, 40, {0, 0, 2, 1}, 0x1020ff00) == -2);
    check(a.call(message_type::cancel_frame, one) == 0);
    compare(model);
    check(b.call(message_type::focus, one) == -2);
    check(b.call(message_type::destroy_window, one) == -2);
    check(b.call(message_type::input, one) == -2);
    const close_payload close{};
    check(b.call(message_type::close_request, one, &close, sizeof(close)) == -2);
    check(a.call(message_type::focus, one, nullptr, 0, 1) == -1);
    const configure_payload resize{0, 20, 30, 60, 30, flag_visible, 0};
    check(a.begin(one, 4, 40, 20) == 0);
    check(a.tile(one, 4, 40, {0, 0, 2, 1}, 0xffe02020) == 0);
    check(a.call(message_type::configure, one, &resize, sizeof(resize)) == 0);
    check(a.commit(one, 4) == -1);
    compare(model);
    check(full[30 * 800 + 20] == 0x002860c0);
    check(full[30 * 800 + 70] == 0x00101820);
    const configure_payload shrink{0, 20, 30, 20, 10, flag_visible, 0};
    check(a.call(message_type::configure, one, &shrink, sizeof(shrink)) == 0);
    check(a.begin(one, 5, 20, 10) == 0);
    check(a.tile(one, 5, 20, {0, 0, 1, 1}, 0xffe02020) == 0);
    check(a.commit(one, 5) == 0);
    compare(model);
    check(a.call(message_type::configure, one, &resize, sizeof(resize)) == 0);
    compare(model);
    check(full[30 * 800 + 20] == 0x00e02020);
    check(full[30 * 800 + 45] == 0x00101820);   // discarded pixels do not reappear
    // Drag capture belongs to the original press even across another app.
    display_event event{};
    event.kind = 3; event.sequence = 1; event.x = 30; event.y = 40; event.buttons = 1;
    check(model.queue_input(event));
    event.sequence = 2; event.x = 90; event.y = 80;
    check(model.queue_input(event));
    input_payload input{};
    check(!model.take_input(b.dispatcher.session(), {two}, input));
    check(model.take_input(a.dispatcher.session(), {one}, input) && input.buttons == 1);
    check(model.take_input(a.dispatcher.session(), {one}, input) && input.x == 90);
    event.sequence = 3; event.buttons = 0;
    check(model.queue_input(event));
    check(model.take_input(a.dispatcher.session(), {one}, input) && input.buttons == 0);
    check(!model.take_input(b.dispatcher.session(), {two}, input));
    event.sequence = 4;
    check(model.queue_input(event));
    check(model.take_input(b.dispatcher.session(), {two}, input));
    event.sequence = 5; event.x = 30; event.y = 40; event.buttons = 1;
    check(model.queue_input(event));
    while (model.take_input(b.dispatcher.session(), {two}, input)) check(input.buttons == 0);
    check(a.call(message_type::close_request, one, &close, sizeof(close)) == 0);
    check(model.get_window({one}) == nullptr && model.get_window({two})->focused);
    event.sequence = 6; event.x = 90; event.y = 80;
    check(!model.queue_input(event));
    check(!model.take_input(b.dispatcher.session(), {two}, input));
    event.sequence = 7; event.buttons = 0;
    check(!model.queue_input(event));
    event.sequence = 8;
    check(model.queue_input(event));
    check(model.take_input(b.dispatcher.session(), {two}, input) && input.buttons == 0);
    compare(model);
    b.dispatcher.transport_closed();
    compare(model);
    check(model.get_window({two}) == nullptr);
    std::printf("MOBIUS_MULTIWINDOW_HOST_PASS checks=%u\n", checks);
}
