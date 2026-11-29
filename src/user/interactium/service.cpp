// SPDX-License-Identifier: Apache-2.0
#include "service.hpp"

namespace xos::interactium {

void service::mark_damage(i32 x, i32 y, u32 width, u32 height) {
    if (width == 0 || height == 0) return;
    const i64 left = x < 0 ? 0 : x;
    const i64 top = y < 0 ? 0 : y;
    const i64 right = static_cast<i64>(x) + width > 800 ? 800 : static_cast<i64>(x) + width;
    const i64 bottom = static_cast<i64>(y) + height > 600 ? 600 : static_cast<i64>(y) + height;
    if (left >= right || top >= bottom) return;
    if (damage_count_ == max_dirty_rects) {
        damage_[0] = {0, 0, 800, 600};
        damage_count_ = 1;
        damaged_ = true;
        return;
    }
    damage_[damage_count_++] = {u32(left), u32(top), u32(right - left), u32(bottom - top)};
    damaged_ = true;
}

void service::mark_damage(const window_state& window) {
    mark_damage(window.x, window.y, window.width, window.height);
}

const service::session* service::find(session_token token) const {
    for (const auto& item : sessions_) if (item.token.value == token.value && token.value != 0) return &item;
    return nullptr;
}

service::session* service::find(session_token token) {
    for (auto& item : sessions_) if (item.token.value == token.value && token.value != 0) return &item;
    return nullptr;
}

session_token service::connect(u64 owner) {
    if (owner == 0) return {};
    for (const auto& item : sessions_) if (item.owner == owner) return {};
    for (auto& item : sessions_) {
        if (item.token.value == 0) {
            item.owner = owner;
            item.token = {next_session_++};
            if (item.token.value == 0) item.token = {next_session_++};
            return item.token;
        }
    }
    return {};
}

bool service::disconnect(session_token token) {
    auto* item = find(token);
    if (!item) return false;
    if (const auto* grabbed = manager_.get(pointer_grab_); grabbed && grabbed->owner == item->owner)
        pointer_grab_ = {};
    for (u32 i = 0; i < max_windows_per_session; ++i) {
        const auto* window = manager_.at(i);
        if (window && window->owner == item->owner) mark_damage(*window);
    }
    if(const auto* w=manager_.get(drag_.source);w&&w->owner==item->owner)drag_={};
    if(const auto* w=manager_.get(drag_.target);w&&w->owner==item->owner)drag_={};
    manager_.destroy_owner(item->owner);
    if (surfaces_) {
        for (u32 i = 0; i < surface_capacity; ++i) {
            if (surfaces_[i].id.valid() && !manager_.get(surfaces_[i].id)) surfaces_[i] = {};
        }
    }
    *item = {};
    return true;
}

window_id service::create_window(session_token token, const create_window_payload& request) {
    const auto* item = find(token);
    if (!item) return {};
    const auto id = manager_.create(item->owner, request);
    if (!id.valid()) return {};
    if (surfaces_) {
        surface_buffer* slot = nullptr;
        for (u32 i = 0; i < surface_capacity; ++i) {
            if (!surfaces_[i].id.valid()) { slot = &surfaces_[i]; break; }
        }
        if (!slot) { (void)manager_.destroy(id, item->owner); return {}; }
        slot->id = id;
        for (u32 i = 0; i < surface_pixels; ++i) slot->pixels[i] = 0xff101820;
    }
    (void)manager_.raise_and_focus(id, item->owner);
    if (const auto* window = manager_.get(id)) mark_damage(*window);
    return id;
}

bool service::destroy_window(session_token token, window_id id) {
    const auto* item = find(token);
    const auto* old_window = manager_.get(id);
    window_state old_copy{};
    if (old_window) old_copy = *old_window;
    if (!item || !manager_.destroy(id, item->owner)) return false;
    if (old_window) mark_damage(old_copy);
    if (pointer_grab_ == id) pointer_grab_ = {};
    if(drag_.source==id||drag_.target==id)drag_={};
    if (surfaces_) for (u32 i = 0; i < surface_capacity; ++i)
        if (surfaces_[i].id == id) surfaces_[i] = {};
    return true;
}

bool service::configure_window(session_token token, window_id id, const configure_payload& request) {
    const auto* item = find(token);
    const auto* old_window = manager_.get(id);
    window_state old_copy{};
    if (old_window) old_copy = *old_window;
    if (!item || !manager_.configure(id, item->owner, request)) return false;
    if (old_window) mark_damage(old_copy);
    (void)manager_.set_visible(id, item->owner, (request.flags & flag_visible) != 0);
    if ((request.flags & flag_visible) == 0) {
        if(pointer_grab_==id)pointer_grab_={};
        if(drag_.source==id||drag_.target==id)drag_={};
    }
    if (const auto* window = manager_.get(id); window && window->visible) mark_damage(*window);
    return true;
}

bool service::focus_window(session_token token, window_id id) {
    const auto* item = find(token);
    if (!item || !manager_.raise_and_focus(id, item->owner)) return false;
    if (const auto* window = manager_.get(id)) mark_damage(*window);
    return true;
}

bool service::accept_frame(session_token token, window_id id, u64 frame_serial) {
    const auto* item = find(token);
    if (!item || !manager_.accept_frame(id, item->owner, frame_serial)) return false;
    return true;
}

bool service::write_tile(session_token token, window_id id, const tile_payload& tile,
                         const u8* pixels, u32 length) {
    const auto* owner_session = find(token);
    const auto* window = manager_.get(id);
    if (!owner_session || !window || window->owner != owner_session->owner || !surfaces_ || !pixels ||
        tile.width == 0 || tile.height == 0 || tile.x > window->width || tile.y > window->height ||
        tile.width > window->width - tile.x || tile.height > window->height - tile.y ||
        u64(tile.width) * tile.height * 4 != length) return false;
    surface_buffer* surface = nullptr;
    for (u32 i = 0; i < surface_capacity; ++i)
        if (surfaces_[i].id == id) { surface = &surfaces_[i]; break; }
    if (!surface) return false;
    for (u32 row = 0; row < tile.height; ++row) {
        for (u32 column = 0; column < tile.width; ++column) {
            const u32 source = (row * tile.width + column) * 4;
            const u32 pixel = u32(pixels[source]) | (u32(pixels[source + 1]) << 8) |
                              (u32(pixels[source + 2]) << 16) | (u32(pixels[source + 3]) << 24);
            surface->pixels[(tile.y + row) * surface_stride + tile.x + column] = pixel;
        }
    }
    mark_damage(window->x + static_cast<i32>(tile.x), window->y + static_cast<i32>(tile.y),
                tile.width, tile.height);
    return true;
}

bool service::write_frame_batch(session_token token, window_id id, const frame_batch_payload& batch,
                                const u8* pixels, u32 length) {
    const auto* owner_session = find(token);
    const auto* window = manager_.get(id);
    if (!owner_session || !window || window->owner != owner_session->owner || !surfaces_ || !pixels ||
        batch.dirty_rect_count == 0 || batch.dirty_rect_count > max_dirty_rects || batch.reserved != 0 ||
        batch.frame.width != window->width || batch.frame.height != window->height ||
        batch.frame.stride < batch.frame.width * 4u || batch.frame.stride > 4096 ||
        batch.frame.bytes < u64(batch.frame.stride) * batch.frame.height ||
        batch.frame.bytes > surface_pixels * 4ull ||
        batch.frame.format != pixel_format::argb8888_premultiplied) return false;
    surface_buffer* surface = nullptr;
    for (u32 i = 0; i < surface_capacity; ++i)
        if (surfaces_[i].id == id) { surface = &surfaces_[i]; break; }
    if (!surface) return false;
    u64 expected = 0;
    for (u32 i = 0; i < batch.dirty_rect_count; ++i) {
        const auto& rect = batch.dirty_rects[i];
        if (!rect.width || !rect.height || rect.x > window->width || rect.y > window->height ||
            rect.width > window->width - rect.x || rect.height > window->height - rect.y ||
            rect.width * 4u > batch.frame.stride) return false;
        expected += u64(rect.width) * rect.height * 4;
    }
    if (expected != length || !manager_.accept_frame(id, owner_session->owner, batch.frame.frame_serial))
        return false;
    u32 offset = 0;
    for (u32 i = 0; i < batch.dirty_rect_count; ++i) {
        const auto& rect = batch.dirty_rects[i];
        const u64 bytes = u64(rect.width) * rect.height * 4;
        if (offset > length || bytes > length - offset) return false;
        for (u32 row = 0; row < rect.height; ++row) {
            const u32* source = reinterpret_cast<const u32*>(pixels + offset + u64(row) * rect.width * 4);
            u32* destination = surface->pixels + u64(rect.y + row) * surface_stride + rect.x;
            for (u32 column = 0; column < rect.width; ++column) {
                destination[column] = source[column];
            }
        }
        offset += static_cast<u32>(bytes);
        mark_damage(window->x + static_cast<i32>(rect.x), window->y + static_cast<i32>(rect.y),
                    rect.width, rect.height);
    }
    return offset == length;
}

i64 service::begin_file_drag(session_token token,window_id source,const u8* bytes,u32 length) {
    const auto* owner_session=find(token);const auto* w=manager_.get(source);
    if(!owner_session||!w||w->owner!=owner_session->owner||!w->visible||pointer_grab_!=source||!(mouse_buttons_&1)||!bytes||!length||length>max_file_offer)return -2;
    if(drag_.active||(drag_.target.valid()&&drag_.result==1))return -3;
    drag_={};drag_.source=source;drag_.active=true;drag_.drop.serial=next_drag_++;
    drag_.drop.length=length;for(u32 i=0;i<length;++i)drag_.drop.offer[i]=bytes[i];return 0;
}
i64 service::cancel_file_drag(session_token token,window_id source) {
    const auto* owner_session=find(token);const auto* w=manager_.get(source);
    if(!owner_session||!w||w->owner!=owner_session->owner||drag_.source!=source)return -2;
    drag_={};return 0;
}
i64 service::file_drag_status(session_token token,window_id source) const {
    const auto* owner_session=find(token);const auto* w=manager_.get(source);
    if(!owner_session||!w||w->owner!=owner_session->owner||drag_.source!=source)return -2;
    return drag_.result;
}
bool service::take_file_drop(session_token token,window_id target,file_drop_payload& drop) {
    const auto* owner_session=find(token);const auto* w=manager_.get(target);
    if(!owner_session||!w||w->owner!=owner_session->owner||drag_.target!=target||drag_.delivered||drag_.result!=1)return false;
    drag_.delivered=true;drop=drag_.drop;return true;
}
i64 service::complete_file_drop(session_token token,window_id target,u64 serial,i64 result) {
    const auto* owner_session=find(token);const auto* w=manager_.get(target);
    if(!owner_session||!w||w->owner!=owner_session->owner||drag_.target!=target||!drag_.delivered||drag_.drop.serial!=serial||drag_.result!=1)return -2;
    drag_.result=result==0?2:-1;return 0;
}

bool service::queue_input(const display_event& source) {
    window_id target{};
    const bool pointer_transition = source.kind == 3 && source.buttons != mouse_buttons_;
    if(source.kind==4||(source.kind==1&&source.code==1))drag_={};
    if (source.kind == 3) {
        const auto hit = manager_.hit_test(source.x, source.y);
        if(drag_.active && (mouse_buttons_&1) && !(source.buttons&1)) {
            drag_.active=false;
            const auto* from=manager_.get(drag_.source);const auto* to=manager_.get(hit.id);
            if(from&&to&&from->owner!=to->owner) {
                drag_.target=hit.id;drag_.drop.x=source.x;drag_.drop.y=source.y;
                drag_.drop.modifiers=source.modifiers;drag_.result=1;
            }
        }
        const bool pressed = source.buttons != 0 && mouse_buttons_ == 0;
        if (pointer_grab_.valid() && !manager_.get(pointer_grab_)) pointer_grab_ = {};
        if (pressed && hit.id.valid()) {
            const auto* window = manager_.get(hit.id);
            if (window && manager_.raise_and_focus(hit.id, window->owner)) {
                pointer_grab_ = hit.id;
                damaged_ = true;
            }
        }
        target = pointer_grab_.valid() ? pointer_grab_ :
                 (hit.id.valid() ? hit.id : manager_.focused());
        mouse_buttons_ = source.buttons;
    } else {
        target = manager_.focused();
        if (source.kind == 4) {
            if (pointer_grab_.valid() && !manager_.get(pointer_grab_)) pointer_grab_ = {};
            target = pointer_grab_.valid() ? pointer_grab_ : manager_.focused();
            mouse_buttons_ = source.buttons;
        }
    }
    const auto* window = manager_.get(target);
    if (!window) return false;
    input_payload payload{};
    payload.input_sequence = source.sequence;
    payload.kind = source.kind == 1 ? input_kind::key_press :
                   source.kind == 2 ? input_kind::key_release :
                   source.kind == 3 ? (pointer_transition ? input_kind::pointer : input_kind::pointer_motion)
                                    : input_kind::resync;
    payload.code = source.code;
    payload.modifiers = source.modifiers;
    payload.buttons = source.buttons;
    payload.x = source.x;
    payload.y = source.y;
    payload.dx = source.dx;
    payload.dy = source.dy;
    payload.lost = source.lost;
    if (source.kind == 3 && !pointer_transition && input_count_ != 0) {
        const u32 tail = (input_head_ + input_count_ - 1) % display_event_capacity;
        auto& queued = inputs_[tail];
        if (queued.ready && queued.target == target &&
            queued.payload.kind == input_kind::pointer_motion && queued.payload.buttons == payload.buttons) {
            queued.payload = payload;
            return true;
        }
    }
    if (input_count_ == display_event_capacity) {
        inputs_[input_head_] = {};
        input_head_ = (input_head_ + 1) % display_event_capacity;
        --input_count_;
    }
    const u32 tail = (input_head_ + input_count_) % display_event_capacity;
    inputs_[tail] = {target, payload, true};
    ++input_count_;
    if ((source.kind == 3 || source.kind == 4) && source.buttons == 0)
        pointer_grab_ = {};
    return true;
}

bool service::take_input(session_token token, window_id target, input_payload& event) {
    const auto* owner_session = find(token);
    const auto* target_window = manager_.get(target);
    if (!owner_session || !target_window || target_window->owner != owner_session->owner) return false;
    for (u32 offset = 0; offset < input_count_; ++offset) {
        const u32 index = (input_head_ + offset) % display_event_capacity;
        if (!inputs_[index].ready || inputs_[index].target != target) continue;
        event = inputs_[index].payload;
        for (u32 move = offset; move + 1 < input_count_; ++move) {
            const u32 destination = (input_head_ + move) % display_event_capacity;
            const u32 next = (input_head_ + move + 1) % display_event_capacity;
            inputs_[destination] = inputs_[next];
        }
        const u32 tail = (input_head_ + input_count_ - 1) % display_event_capacity;
        inputs_[tail] = {};
        --input_count_;
        return true;
    }
    return false;
}

u32 service::take_damage(dirty_rect* output, u32 capacity) {
    if (!output || capacity == 0) {
        damage_count_ = 0;
        damaged_ = false;
        return 0;
    }
    const u32 count = damage_count_ < capacity ? damage_count_ : capacity;
    for (u32 i = 0; i < count; ++i) output[i] = damage_[i];
    damage_count_ = 0;
    damaged_ = false;
    return count;
}

bool service::compose(u32* destination, u32 width, u32 height, u32 background) {
    if (!surfaces_) return false;
    surface_view views[surface_capacity]{};
    u32 count = 0;
    for (u32 i = 0; i < surface_capacity; ++i) {
        const auto* window = manager_.get(surfaces_[i].id);
        if (!window) continue;
        views[count++] = {window->id, surfaces_[i].pixels, window->width, window->height,
                          surface_stride * 4};
    }
    return compositor_.compose(manager_, views, count, destination, width, height, background);
}

bool service::compose_damage(u32* destination, u32 width, u32 height, u32 background,
                             const dirty_rect* regions, u32 region_count) {
    if (!surfaces_) return false;
    surface_view views[surface_capacity]{};
    u32 count = 0;
    for (u32 i = 0; i < surface_capacity; ++i) {
        const auto* window = manager_.get(surfaces_[i].id);
        if (!window) continue;
        views[count++] = {window->id, surfaces_[i].pixels, window->width, window->height,
                          surface_stride * 4};
    }
    return compositor_.compose_regions(manager_, views, count, destination, width, height,
                                       background, regions, region_count);
}

} // namespace xos::interactium
