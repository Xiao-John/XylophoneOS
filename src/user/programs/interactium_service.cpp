// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include <xos/sdk.hpp>
#include <xos/display_client.hpp>
#include <xos/thread_abi.hpp>
#include "../interactium/ipc_transport.hpp"
#include "../interactium/service_loop.hpp"
#include "cursor_assets.hpp"
#include "../interactium/client_gate.hpp"
#include "../interactium/control_server.hpp"
#include "../interactium/ipc_shared_buffer.hpp"

namespace {
using namespace xos;
using namespace xos::interactium;

surface_pool surfaces;
clipboard_storage clipboard;
u32 display_pixels[800 * 600];
// The event loop is serialized: one private snapshot suffices for all sessions.
u8 shared_snapshot[shared_buffer_bytes];

u32 cursor_index(cursor_shape shape) { return static_cast<u32>(shape); }
void cursor_origin(cursor_shape shape, i32 x, i32 y, i32 &ox, i32 &oy) {
    if (shape == cursor_shape::arrow || shape == cursor_shape::left || shape == cursor_shape::background_running) { ox=x-5; oy=y-4; }
    else { ox=x-16; oy=y-16; }
}
u32 blend_channel(u32 background, u32 foreground, u32 alpha) {
    return (background * (255-alpha) + foreground * alpha) / 255;
}
void draw_arc(u32* pixels, u32 width, u32 height, i32 cx, i32 cy, i32 radius, i32 phase,
              u32 color, u32 alpha) {
    static constexpr int points[16][2]={{10,0},{9,4},{7,7},{4,9},{0,10},{-4,9},{-7,7},{-9,4},{-10,0},{-9,-4},{-7,-7},{-4,-9},{0,-10},{4,-9},{7,-7},{9,-4}};
    const i32 offset=(phase/24)%16;
    for (i32 step=0; step<12; ++step) {
        const auto &point=points[(offset+step)%16];
        const i32 x=cx + radius*point[0]/10;
        const i32 y=cy + radius*point[1]/10;
        for(i32 dy=-1;dy<=1;++dy)for(i32 dx=-1;dx<=1;++dx) {
            const i32 px=x+dx,py=y+dy;if(px<0||py<0||px>=static_cast<i32>(width)||py>=static_cast<i32>(height))continue;
            const u32 old=pixels[static_cast<u32>(py)*width+static_cast<u32>(px)];
            const u32 a=(alpha*static_cast<u32>(12-step))/12;
            pixels[static_cast<u32>(py)*width+static_cast<u32>(px)]=0xff000000u|
                (blend_channel((old>>16)&255,(color>>16)&255,a)<<16)|
                (blend_channel((old>>8)&255,(color>>8)&255,a)<<8)|blend_channel(old&255,color&255,a);
        }
    }
}
// The pointer is composited last by Interactium, never baked into client frames.
void draw_cursor(u32* pixels, const u32* scene, u32 width, u32 height, i32 x, i32 y,
                 cursor_shape shape, i32 phase, u32 &color, u32 &target_color) {
    i32 ox,oy;cursor_origin(shape,x,y,ox,oy);
    u32 average=0,count=0;
    for(i32 dy=-2;dy<=2;++dy)for(i32 dx=-2;dx<=2;++dx){const i32 px=x+dx,py=y+dy;if(px>=0&&py>=0&&px<static_cast<i32>(width)&&py<static_cast<i32>(height)){const u32 p=scene[static_cast<u32>(py)*width+static_cast<u32>(px)];average+=((p>>16)&255)*299/1000+((p>>8)&255)*587/1000+(p&255)*114/1000;++count;}}
    const u32 luminance=count?average/count:128;
    // Keep a wide hysteresis band so a cursor does not flip at every edge or
    // antialiased pixel. The previous target remains active in the middle band.
    if(luminance<=96)target_color=0xfff4f6f8;
    else if(luminance>=160)target_color=0xff26282b;
    for(u32 c=0;c<3;++c){const i32 old=(color>>(16-8*c))&255, next=(target_color>>(16-8*c))&255; const i32 delta=next-old; const i32 step=delta/16 + (delta>0?1:(delta<0?-1:0)); const i32 value_i=old+step; const u32 value=static_cast<u32>(value_i<0?0:value_i>255?255:value_i); color=(color&~(255u<<(16-8*c)))|(value<<(16-8*c));}
    for(u32 row=0;row<cursor_asset_size;++row)for(u32 column=0;column<cursor_asset_size;++column){const u32 mask=cursor_masks[cursor_index(shape)][row*cursor_asset_size+column];if(!mask)continue;const i32 px=ox+static_cast<i32>(column),py=oy+static_cast<i32>(row);if(px<0||py<0||px>=static_cast<i32>(width)||py>=static_cast<i32>(height))continue;const u32 a=mask*230/255,p=scene[static_cast<u32>(py)*width+static_cast<u32>(px)];pixels[static_cast<u32>(py)*width+static_cast<u32>(px)]=0xff000000u|(blend_channel((p>>16)&255,(color>>16)&255,a)<<16)|(blend_channel((p>>8)&255,(color>>8)&255,a)<<8)|blend_channel(p&255,color&255,a);}
    if(shape==cursor_shape::background_running)draw_arc(pixels,width,height,ox+26,oy+7,5,phase,color,230);
    if(shape==cursor_shape::busy)draw_arc(pixels,width,height,ox+16,oy+16,9,phase,color,230);
}

dirty_rect cursor_rect(u32 width,u32 height,i32 x,i32 y) {
    const i32 left=x-24<0?0:x-24,top=y-24<0?0:y-24;
    const i32 right=x+32>static_cast<i32>(width)?static_cast<i32>(width):x+32;
    const i32 bottom=y+32>static_cast<i32>(height)?static_cast<i32>(height):y+32;
    if(left>=right||top>=bottom)return {};
    return {static_cast<u32>(left),static_cast<u32>(top),static_cast<u32>(right-left),static_cast<u32>(bottom-top)};
}

void draw_default_cursor(u32* pixels, u32 width, u32 height, i32 x, i32 y) {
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
    manager.attach_clipboard(clipboard);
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

    bool desktop_cursor = false;
    auto shape = manager.current_cursor_shape();
    u32 cursor_color = 0xff808080, target_color = 0xfff4f6f8;
    i32 phase = 0;
    u64 next_cursor_frame = 0;
    auto invalidate_cursor = [&](i32 x, i32 y) {
        const auto r = cursor_rect(mode.width, mode.height, x, y);
        if (r.width && r.height) manager.invalidate(r.x, r.y, r.width, r.height);
    };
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
        manager.advance_clock(now);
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
                    invalidate_cursor(cursor_x, cursor_y);
                    invalidate_cursor(event.x, event.y);
                }
                cursor_x = event.x;
                cursor_y = event.y;
            }
        }
        else if (input_result != display_again) return shutdown(11);
        bool next_desktop_cursor = false;
        for (u32 slot = 0; slot < window_table_capacity; ++slot) {
            const auto* window = manager.window_at(slot);
            if (window && window->id.valid() && window->visible && window->role == window_role::desktop) {
                next_desktop_cursor = true;
                break;
            }
        }
        const auto next_shape = manager.current_cursor_shape();
        if (next_desktop_cursor != desktop_cursor || (next_desktop_cursor &&
            (next_shape != shape || (now >= next_cursor_frame &&
             (shape == cursor_shape::busy || shape == cursor_shape::background_running ||
              cursor_color != target_color))))) {
            desktop_cursor = next_desktop_cursor;
            invalidate_cursor(cursor_x, cursor_y);
            shape = next_shape;
            phase = (phase + 24) % (16 * 24);
            next_cursor_frame = now + 33000000u;
        }
        dirty_rect damage{};
        if (manager.take_damage(damage)) {
            progressed = true;
            const auto cursor = cursor_rect(mode.width, mode.height, cursor_x, cursor_y);
            const bool overlap = damage.x < cursor.x + cursor.width && cursor.x < damage.x + damage.width &&
                                 damage.y < cursor.y + cursor.height && cursor.y < damage.y + damage.height;
            if (overlap) {
                // Recompose every cursor pixel before blending; this also erases the old cursor.
                manager.invalidate(damage.x, damage.y, damage.width, damage.height);
                invalidate_cursor(cursor_x, cursor_y);
                (void)manager.take_damage(damage);
            }
            if (!manager.compose_region(display_pixels, mode.width, mode.height, 0xff273342, damage)) return shutdown(12);
            if (overlap) {
                if (desktop_cursor) draw_cursor(display_pixels, display_pixels, mode.width, mode.height,
                                                cursor_x, cursor_y, shape, phase, cursor_color, target_color);
                else draw_default_cursor(display_pixels, mode.width, mode.height, cursor_x, cursor_y);
            }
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
