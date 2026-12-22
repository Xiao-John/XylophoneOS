// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include <xos/sdk.hpp>
#include <xos/display_client.hpp>
#include <xos/thread_abi.hpp>
#include "../interactium/ipc_transport.hpp"
#include "../interactium/service_loop.hpp"
#include "../interactium/client_gate.hpp"
#include "../interactium/control_server.hpp"
#include "../interactium/ipc_shared_buffer.hpp"

namespace {
using namespace xos;
using namespace xos::interactium;

surface_buffer surfaces[surface_capacity];
u32 display_pixels[800 * 600];
// The event loop is serialized: one private snapshot suffices for all sessions.
u8 shared_snapshot[shared_buffer_bytes];

// The pointer is composited last by Interactium, never baked into client frames.
void draw_cursor(u32* pixels, u32 width, u32 height, i32 x, i32 y) {
    for (u32 row = 0; row < 18; ++row) {
        const u32 row_width = 1 + row * 12 / 17;
        for (u32 column = 0; column < row_width; ++column) {
            const i32 px = x + static_cast<i32>(column);
            const i32 py = y + static_cast<i32>(row);
            if (px < 0 || py < 0 || px >= static_cast<i32>(width) || py >= static_cast<i32>(height)) continue;
            const bool outline = column == 0 || column + 1 == row_width || row == 17;
            pixels[static_cast<u32>(py) * width + static_cast<u32>(px)] = outline ? 0xff101820 : 0xfff5f7fa;
        }
    }
}

struct client_slot {
    ipc_session_transport transport{};
    ipc_shared_buffer upload;
    client_gate gate;
    client_slot(service& manager, u32 slot, bool shared)
        : upload(vm_arena_begin + 0x1200000 + u64(slot) * shared_buffer_bytes, shared_snapshot, shared),
          gate(manager, &upload) {}
};
}

extern "C" int xos_user_main(const xos::startup_info*) {
    using namespace xos;
    using namespace xos::sdk;
    service manager(surfaces);
    admission_table admission;
    control_server control(admission, manager);
    if (!control.open()) return 14;
    display_client display;
    if (display.open() != 0) return 8;
    display_mode mode{};
    if (display.mode(mode) != 0 || mode.width != 800 || mode.height != 600 ||
        mode.stride != 800 * 4 || display.focus(true) != 0) {
        (void)display.close();
        return 9;
    }
    ipc_v1_feature_query features{};
    const u64 shared_features = static_cast<u64>(ipc_v1_feature::bulk_grant) |
        static_cast<u64>(ipc_v1_feature::grant_release) | static_cast<u64>(ipc_v1_feature::delegation_consent);
    const bool shared = ipc_v1::query_features(features, false, true, true) == 0 &&
        (features.supported_features & shared_features) == shared_features;
    client_slot clients[] = {client_slot(manager, 0, shared), client_slot(manager, 1, shared),
                             client_slot(manager, 2, shared), client_slot(manager, 3, shared)};
    if (ipc_name_publish("interactium") != 0) {
        (void)display.focus(false);
        (void)display.close();
        return 10;
    }
    manager.invalidate(0, 0, mode.width, mode.height);
    i32 cursor_x = static_cast<i32>(mode.width / 2);
    i32 cursor_y = static_cast<i32>(mode.height / 2);

    const auto shutdown = [&](int code) {
        control.close();
        for (auto& client : clients) client.gate.close();
        (void)ipc_name_unpublish("interactium");
        (void)display.focus(false);
        (void)display.close();
        return code;
    };

    const i64 ready_at = syscall(sys_clock_monotonic);
    if (ready_at < 0 || !control.ready(static_cast<u64>(ready_at))) return shutdown(14);
    print("[interactium-service] ready display=800x600\n");

    for (;;) {
        bool progressed = false;
        const i64 sampled = syscall(sys_clock_monotonic);
        if (sampled < 0 || !control.poll(static_cast<u64>(sampled))) return shutdown(14);
        const u64 now = static_cast<u64>(sampled);
        // Revocations and expired handshakes release their windows and slot
        // before considering another connection or delivering hardware input.
        for (auto& client : clients) {
            client.upload.reap();
            if (!client.gate.active()) continue;
            const auto result = client.gate.step(now);
            progressed |= result != loop_result::again;
        }
        // Drain one connection even if all window slots are occupied. An
        // ungranted peer never consumes a slot, and cannot block private control.
        ipc_channel channel{};
        const i64 accepted = ipc_name_try_accept(channel);
        if (accepted == 0) {
            bool attached = false;
            ipc_session_transport candidate(channel);
            const u64 peer = candidate.authenticated_owner();
            observe_native::snapshot identity{};
            bool pending_upload = false;
            for (const auto& client : clients) pending_upload |= client.upload.owned_by(peer);
            if (peer && !pending_upload &&
                control_detail::observe(observe_native::query::service, channel.receive, identity, peer) == observe_native::result::ok) {
                for (auto& client : clients) {
                    if (client.gate.active() || !client.upload.reusable()) continue;
                    client.transport.bind(channel);
                    attached = client.gate.bind(client.transport, admission, peer, identity.image_generation, now);
                    break;
                }
            }
            if (!attached) candidate.close();
            progressed = true;
        } else if (accepted != process_error_would_block) return shutdown(11);
        display_event event{};
        const i64 input_result = display.input(event);
        if (input_result == 0) {
            progressed = true;
            (void)manager.queue_input(event);
            if (event.kind == 3 || event.kind == 4) {
                if (cursor_x != event.x || cursor_y != event.y) {
                    manager.invalidate(cursor_x, cursor_y, 13, 18);
                    manager.invalidate(event.x, event.y, 13, 18);
                }
                cursor_x = event.x;
                cursor_y = event.y;
            }
        }
        else if (input_result != display_again) return shutdown(11);
        dirty_rect damage{};
        if (manager.take_damage(damage)) {
            progressed = true;
            if (!manager.compose_region(display_pixels, mode.width, mode.height, 0xff273342, damage)) return shutdown(12);
            draw_cursor(display_pixels, mode.width, mode.height, cursor_x, cursor_y);
            const display_present frame{1, sizeof(display_present), reinterpret_cast<u64>(display_pixels),
                                        mode.bytes, mode.stride, display_xrgb8888,
                                        {damage.x, damage.y, damage.width, damage.height}};
            if (display.present(frame) != 0) return shutdown(13);
        }
        if (progressed) yield();
        else {
            // Display v1 and named IPC have no common wait set. Sleep on the
            // existing monotonic clock between bounded readiness scans; do not
            // keep an idle desktop runnable or change either public ABI.
            (void)syscall(sys_sleep_until, now + 10000000u);
        }
    }
}
