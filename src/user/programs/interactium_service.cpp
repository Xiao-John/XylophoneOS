// SPDX-License-Identifier: Apache-2.0
#include <xos/sdk.hpp>
#include <xos/display_client.hpp>
#include <xos/thread_core.hpp>
#include "../interactium/ipc_transport.hpp"
#include "../interactium/service_loop.hpp"
#include "cursor_assets.hpp"

namespace {
using namespace xos;
using namespace xos::interactium;

surface_buffer surfaces[surface_capacity];
u32 display_pixels[800 * 600];
u32 scene_pixels[800 * 600];
u8 frame_transfer[xos::ipc_buffer_max_bytes];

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
            const u32 a=(alpha*(12-step))/12;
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
    if(shape==cursor_shape::background_running)draw_arc(pixels,width,height,ox+26/1,oy+7,5,phase,color,230);
    if(shape==cursor_shape::busy)draw_arc(pixels,width,height,ox+16,oy+16,9,phase,color,230);
}

dirty_rect cursor_rect(u32 width,u32 height,i32 x,i32 y) {
    const i32 left=x-24<0?0:x-24,top=y-24<0?0:y-24;
    const i32 right=x+32>static_cast<i32>(width)?static_cast<i32>(width):x+32;
    const i32 bottom=y+32>static_cast<i32>(height)?static_cast<i32>(height):y+32;
    if(left>=right||top>=bottom)return {};
    return {static_cast<u32>(left),static_cast<u32>(top),static_cast<u32>(right-left),static_cast<u32>(bottom-top)};
}

void copy_rect(const u32* source,u32* destination,u32 width,const dirty_rect& rect) {
    for(u32 row=rect.y;row<rect.y+rect.height;++row) {
        const u64 offset=u64(row)*width+rect.x;
        for(u32 column=0;column<rect.width;++column)destination[offset+column]=source[offset+column];
    }
}

struct client_slot {
    ipc_session_transport transport{};
    service_loop loop;
    bool active = false;
    explicit client_slot(service& manager) : loop(manager) {}
};
}

extern "C" int xos_user_main(const xos::startup_info*) {
    using namespace xos;
    using namespace xos::sdk;
    service manager(surfaces);
    display_client display;
    if (display.open() != 0) return 8;
    display_mode mode{};
    if (display.mode(mode) != 0 || mode.width != 800 || mode.height != 600 ||
        mode.stride != 800 * 4 || display.focus(true) != 0) {
        (void)display.close();
        return 9;
    }
    client_slot clients[] = {client_slot(manager), client_slot(manager),
                             client_slot(manager), client_slot(manager)};
    if (ipc_name_publish("interactium") != 0) {
        (void)display.focus(false);
        (void)display.close();
        return 10;
    }
    print("[interactium-service] ready display=800x600\n");
    i32 cursor_x = static_cast<i32>(mode.width / 2);
    i32 cursor_y = static_cast<i32>(mode.height / 2);
    i32 presented_cursor_x=cursor_x,presented_cursor_y=cursor_y;
    cursor_shape presented_cursor_shape=manager.current_cursor_shape();
    i32 cursor_phase=0;
    u32 cursor_color=0xff808080, cursor_target_color=0xfff4f6f8;
    u64 next_cursor_animation=0;
    bool scene_ready=false;

    for (;;) {
        // Drain a bounded input burst before servicing client frames. Rendering
        // must not make button/key events wait behind stale mouse samples.
        bool pointer_damage = false;
        for (u32 i = 0; i < display_event_capacity; ++i) {
            display_event event{};
            const i64 result = display.input(event);
            if (result == display_again) break;
            if (result != 0) return 11;
            (void)manager.queue_input(event);
            if (event.kind == 3 || event.kind == 4) {
                pointer_damage |= cursor_x != event.x || cursor_y != event.y;
                cursor_x = event.x;
                cursor_y = event.y;
            }
        }
        const auto current_cursor_shape=manager.current_cursor_shape();
        const u64 now=xos::thread::clock();
        if(current_cursor_shape==cursor_shape::background_running||current_cursor_shape==cursor_shape::busy) {
            if(now>=next_cursor_animation){cursor_phase=(cursor_phase+24)%360;next_cursor_animation=now+33000000;pointer_damage=true;}
        }
        pointer_damage |= current_cursor_shape!=presented_cursor_shape;
        for (auto& client : clients) {
            if (client.active) continue;
            ipc_channel channel{};
            const i64 accepted = ipc_name_try_accept(channel);
            if (accepted == 0) {
                client.transport.bind(channel);
                client.loop.bind(client.transport);
                client.active = true;
            } else if (accepted != process_error_would_block) {
                return 11;
            }
            break;
        }
        for (auto& client : clients) {
            if (!client.active) continue;
            const auto result = client.loop.step(frame_transfer, sizeof(frame_transfer));
            if (result == loop_result::session_closed || result == loop_result::transport_error) {
                client.active = false;
            }
        }
        dirty_rect damage[max_dirty_rects]{};
        const u32 damage_count = manager.take_damage(damage, max_dirty_rects);
        const bool full_scene=!scene_ready;
        if(full_scene) {
            if(!manager.compose(scene_pixels,mode.width,mode.height,0xff273342))return 12;
            scene_ready=true;
        } else if(damage_count &&
                  !manager.compose_damage(scene_pixels,mode.width,mode.height,0xff273342,damage,damage_count))return 12;

        dirty_rect present_regions[max_dirty_rects+1]{};
        u32 present_count=0;
        if(full_scene)present_regions[present_count++]={0,0,mode.width,mode.height};
        else for(u32 i=0;i<damage_count;++i)present_regions[present_count++]=damage[i];
        if(pointer_damage&&!full_scene) {
            const auto old_cursor=cursor_rect(mode.width,mode.height,presented_cursor_x,presented_cursor_y);
            const auto new_cursor=cursor_rect(mode.width,mode.height,cursor_x,cursor_y);
            if(old_cursor.width&&new_cursor.width) {
                const u32 left=old_cursor.x<new_cursor.x?old_cursor.x:new_cursor.x;
                const u32 top=old_cursor.y<new_cursor.y?old_cursor.y:new_cursor.y;
                const u32 right=old_cursor.x+old_cursor.width>new_cursor.x+new_cursor.width?
                    old_cursor.x+old_cursor.width:new_cursor.x+new_cursor.width;
                const u32 bottom=old_cursor.y+old_cursor.height>new_cursor.y+new_cursor.height?
                    old_cursor.y+old_cursor.height:new_cursor.y+new_cursor.height;
                present_regions[present_count++]={left,top,right-left,bottom-top};
            } else if(old_cursor.width)present_regions[present_count++]=old_cursor;
            else if(new_cursor.width)present_regions[present_count++]=new_cursor;
        }
        if(present_count) {
            for(u32 i=0;i<present_count;++i)copy_rect(scene_pixels,display_pixels,mode.width,present_regions[i]);
            draw_cursor(display_pixels,scene_pixels,mode.width,mode.height,cursor_x,cursor_y,current_cursor_shape,cursor_phase,cursor_color,cursor_target_color);
            for(u32 i=0;i<present_count;++i) {
                const auto &rect=present_regions[i];
                const display_present frame{1,sizeof(display_present),reinterpret_cast<u64>(display_pixels),
                    mode.bytes,mode.stride,display_xrgb8888,{rect.x,rect.y,rect.width,rect.height}};
                if(display.present(frame)!=0)return 13;
            }
            presented_cursor_x=cursor_x;presented_cursor_y=cursor_y;
            presented_cursor_shape=current_cursor_shape;
        }
        yield();
    }
}
