// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include "service.hpp"
#include <xos/text.hpp>

namespace xos::interactium {

namespace {
void count_pressure(u64& counter) {
    if (counter != ~u64{0}) ++counter;
}

void copy_row(u32* destination, const u32* source, u32 width) {
    for (u32 x = 0; x < width; ++x) destination[x] = source[x];
}

input_payload make_payload(const display_event& source) {
    input_payload payload{};
    payload.kind = source.kind == 1 ? input_kind::key_press :
                   source.kind == 2 ? input_kind::key_release :
                   source.kind == 3 ? input_kind::pointer : input_kind::resync;
    payload.code = source.code;
    payload.modifiers = source.modifiers;
    payload.buttons = source.buttons;
    payload.x = source.x;
    payload.y = source.y;
    payload.dx = source.dx;
    payload.dy = source.dy;
    payload.lost = source.lost;
    return payload;
}
}

void service::invalidate(i64 x, i64 y, u32 width, u32 height) {
    const i64 right = x + width > 800 ? 800 : x + width;
    const i64 bottom = y + height > 600 ? 600 : y + height;
    const i64 left = x < 0 ? 0 : x;
    const i64 top = y < 0 ? 0 : y;
    if (right <= left || bottom <= top) return;
    if (!damaged_) {
        damage_ = {u32(left), u32(top), u32(right - left), u32(bottom - top)};
    } else {
        const u32 union_left = u32(left) < damage_.x ? u32(left) : damage_.x;
        const u32 union_top = u32(top) < damage_.y ? u32(top) : damage_.y;
        const u32 union_right = u32(right) > damage_.x + damage_.width ?
                                    u32(right) : damage_.x + damage_.width;
        const u32 union_bottom = u32(bottom) > damage_.y + damage_.height ?
                                     u32(bottom) : damage_.y + damage_.height;
        damage_ = {union_left, union_top, union_right - union_left, union_bottom - union_top};
    }
    damaged_ = true;
}

void service::invalidate(const window_state& window) {
    if (window.visible) invalidate(window.x, window.y, window.width, window.height);
}

const service::session* service::find(session_token token) const {
    for (const auto& item : sessions_) if (item.token.value == token.value && token.value != 0) return &item;
    return nullptr;
}

service::session* service::find(session_token token) {
    for (auto& item : sessions_) if (item.token.value == token.value && token.value != 0) return &item;
    return nullptr;
}

resource_observation service::observe_resources() const {
    resource_observation observation{};
    observation.sessions.limit = max_sessions;
    observation.windows.limit = window_table_capacity;
    observation.windows_per_session = max_windows_per_session;
    observation.input_queue = {input_count_, display_event_capacity};
    observation.session_capacity_denials = session_capacity_denials_;
    observation.window_capacity_denials = window_capacity_denials_;
    observation.surface_capacity_denials = surface_capacity_denials_;
    observation.input_queue_evictions = input_queue_evictions_;

    for (const auto& item : sessions_)
        if (item.token.value != 0) ++observation.sessions.used;
    for (u32 i = 0; i < window_table_capacity; ++i) {
        if (!manager_.at(i)->id.valid()) continue;
        ++observation.windows.used;
        observation.pending_input_loss += pending_lost_[i];
    }
    if (surfaces_) {
        observation.drawable_surfaces.limit = surface_capacity;
        for (u32 i = 0; i < surface_capacity; ++i)
            if (surfaces_[i].id.valid()) ++observation.drawable_surfaces.used;
    }
    return observation;
}

session_token service::connect(u64 owner, bool launch_activation, u32 capabilities,
                               const admission_table* admission, admission_ticket ticket) {
    if (owner == 0) return {};
    for (const auto& item : sessions_) if (item.owner == owner) return {};
    for (auto& item : sessions_) {
        if (item.token.value == 0) {
            item.owner = owner;
            item.capabilities = capabilities;
            item.admission = admission;
            item.ticket = ticket;
            item.launch_activation = launch_activation;
            item.token = {next_session_++};
            if (item.token.value == 0) item.token = {next_session_++};
            return item.token;
        }
    }
    count_pressure(session_capacity_denials_);
    return {};
}

bool service::disconnect(session_token token) {
    auto* item = find(token);
    if (!item) return false;
    if (clipboard_desktop_.value == token.value) clear_clipboard();
    if (appearance_.publisher.value == token.value) appearance_ = {};
    if (transfer_.client.value == token.value || transfer_.desktop.value == token.value) transfer_ = {};
    for (u32 i = 0; i < window_table_capacity; ++i) {
        const auto* window = manager_.at(i);
        if (window && window->id.valid() && window->owner == item->owner) {
            invalidate(*window);
            release_window(window->id, i);
        }
    }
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
    auto* item = find(token);
    if (!item) return {};
    const auto* focused = manager_.get(manager_.focused());
    const bool activate = item->launch_activation || (focused && focused->owner == item->owner);
    bool capacity_exhausted = false;
    const auto id = manager_.create(item->owner, request, &capacity_exhausted);
    if (!id.valid()) {
        if (capacity_exhausted) count_pressure(window_capacity_denials_);
        return {};
    }
    // Slots are reused, so a new window starts with clean input bookkeeping.
    reset_window_state(id);
    if (surfaces_) {
        surface_buffer* slot = nullptr;
        u32 free_surfaces = 0, owners_with_surfaces = 0;
        bool owner_has_surface = false;
        for (u32 i = 0; i < surface_capacity; ++i) {
            if (!surfaces_[i].id.valid()) {
                ++free_surfaces;
                if (!slot) slot = &surfaces_[i];
            }
        }
        for (const auto& peer : sessions_) {
            if (!peer.token.value) continue;
            for (u32 i = 0; i < surface_capacity; ++i) {
                const auto* drawable = manager_.get(surfaces_[i].id);
                if (!drawable || drawable->owner != peer.owner) continue;
                ++owners_with_surfaces;
                owner_has_surface |= peer.owner == item->owner;
                break;
            }
        }
        // Keep a first drawable for every admitted/potential session. Only
        // the remaining slots are borrowable; never evict an accepted window.
        const u32 reserved = (max_sessions - owners_with_surfaces) * reserved_surfaces_per_session;
        if (owner_has_surface && free_surfaces <= reserved) slot = nullptr;
        if (!slot) {
            (void)manager_.destroy(id, item->owner);
            count_pressure(surface_capacity_denials_);
            return {};
        }
        slot->id = id;
        for (u32 i = 0; i < surface_pixels; ++i) slot->pixels[i] = 0xff101820;
    }
    if (activate) {
        (void)manager_.raise_and_focus(id, item->owner);
        item->launch_activation = false;
    } else {
        // A background client cannot cover the active window by creating a new
        // full-screen surface. Raising it requires an actual pointer activation.
        (void)manager_.lower(id, item->owner);
    }
    invalidate(*manager_.get(id));
    return id;
}

bool service::destroy_window(session_token token, window_id id) {
    auto* item = find(token);
    if (!item) return false;
    const auto* window = manager_.get(id);
    if (!window || window->owner != item->owner) return false;
    const window_state previous = *window;
    const u32 slot = window_slot(id);   // resolve before the window disappears
    if (!manager_.destroy(id, item->owner)) return false;
    if (item->staging_for(id)) item->target = nullptr;
    invalidate(previous);
    release_window(id, slot);
    if (surfaces_) for (u32 i = 0; i < surface_capacity; ++i)
        if (surfaces_[i].id == id) surfaces_[i] = {};
    return true;
}

bool service::configure_window(session_token token, window_id id, const configure_payload& request) {
    auto* item = find(token);
    const auto* window = manager_.get(id);
    if (!item || !window || window->owner != item->owner) return false;
    const window_state previous = *window;
    if (!manager_.configure(id, item->owner, request)) return false;
    if (item->staging_for(id)) item->target = nullptr;
    (void)manager_.set_visible(id, item->owner, (request.flags & flag_visible) != 0);
    // A resize preserves only the old/new intersection. Erase every other
    // pixel, so shrinking and expanding cannot reveal previously hidden data.
    if (surfaces_ && (previous.width != request.width || previous.height != request.height)) {
        for (u32 i = 0; i < surface_capacity; ++i) {
            if (surfaces_[i].id != id) continue;
            const u32 kept_width = previous.width < request.width ? previous.width : request.width;
            const u32 kept_height = previous.height < request.height ? previous.height : request.height;
            for (u32 y = 0; y < surface_rows; ++y)
                for (u32 x = 0; x < surface_stride; ++x)
                    if (x >= kept_width || y >= kept_height)
                        surfaces_[i].pixels[y * surface_stride + x] = 0xff101820;
        }
    }
    if (!window->visible) hide_window(id);
    invalidate(previous);
    invalidate(*manager_.get(id));
    return true;
}

void service::hide_window(window_id id) {
    if (drag_.source == id || drag_.target == id) drag_ = {};
    if (pointer_target_ == id) pointer_target_ = {};
    if (pointer_capture_ == id) {
        pointer_capture_ = {};
        pointer_suppressed_ = mouse_buttons_ != 0;
    }
    // Retain the key press owners so their releases cannot migrate to a
    // different app. Close notifications are independent of input focus.
    purge_input(id, true);
}

const service::session* service::managed_application(session_token desktop, u64 pid, u64 generation) const {
    const auto* shell = find(desktop);
    if (!shell || !(shell->capabilities & capability_shell_windows) || !shell->admission) return nullptr;
    for (const auto& app : sessions_) {
        if (app.owner == pid && app.admission == shell->admission &&
            shell->admission->may_manage(shell->ticket, shell->owner, app.ticket, pid, generation)) return &app;
    }
    return nullptr;
}

bool service::application_windows(session_token desktop, const application_windows_payload& request,
                                  application_windows_reply& reply) const {
    reply = {};
    const auto* app = managed_application(desktop, request.pid, request.generation);
    if (!app) return false;
    for (u32 slot = 0; slot < window_table_capacity; ++slot) {
        const auto& window = *manager_.at(slot);
        if (!window.id.valid() || window.owner != app->owner || window.role != window_role::normal) continue;
        if (reply.count == max_windows_per_session) return false;
        const u32 flags = (window.visible ? window_visible : 0) | (window.focused ? window_active : 0) |
            (window.minimized ? window_minimized : 0) |
            (app->capabilities & capability_close_event ? window_accepts_close : 0);
        u32 pos = reply.count++;
        while (pos && reply.windows[pos - 1].object > window.id.value) {
            reply.windows[pos] = reply.windows[pos - 1];
            --pos;
        }
        reply.windows[pos] = {window.id.value, window.x, window.y, window.width, window.height, flags, 0};
    }
    return true;
}

i64 service::manage_window(session_token desktop, window_id id, const manage_window_payload& request) {
    const auto* app = managed_application(desktop, request.pid, request.generation);
    const auto* window = manager_.get(id);
    if (!app || !window || window->owner != app->owner || window->role != window_role::normal) return -2;
    switch (request.action) {
    case window_action::request_close: {
        if (!(app->capabilities & capability_close_event)) return -4;
        // One outstanding request per object. It remains cancellable by the
        // client and cannot be displaced by a burst of hardware events.
        for (u32 i = 0; i < input_count_; ++i) {
            const auto& entry = inputs_[(input_head_ + i) % display_event_capacity];
            if (entry.target == id && entry.payload.kind == input_kind::close) return -3;
        }
        input_payload close{};
        close.kind = input_kind::close;
        close.input_sequence = assign_sequence(id, 1);
        return put_input(id, close) ? 0 : -3;
    }
    case window_action::minimize:
        invalidate(*window);
        if (!manager_.set_minimized(id, app->owner, true)) return -2;
        hide_window(id);
        return 0;
    case window_action::restore:
        if (!manager_.set_minimized(id, app->owner, false)) return -2;
        if (!window->visible) return 0;
        break;
    case window_action::activate:
        break;
    default:
        return -1;
    }
    if (!manager_.raise_and_focus(id, app->owner)) return -2;
    invalidate(*window);
    return 0;
}

bool service::switch_window() {
    const session* desktop = nullptr;
    for (const auto& item : sessions_)
        if (item.capabilities & capability_shell_windows) desktop = &item;
    if (!desktop) return false;
    const window_state* first = nullptr;
    const window_state* next = nullptr;
    const u64 current = manager_.focused().value;
    for (const auto& app : sessions_) {
        if (!app.token.value || &app == desktop ||
            !managed_application(desktop->token, app.owner, app.ticket.generation)) continue;
        for (u32 i = 0; i < window_table_capacity; ++i) {
            const auto& window = *manager_.at(i);
            if (!window.visible || window.owner != app.owner || window.role != window_role::normal) continue;
            if (!first || window.id.value < first->id.value) first = &window;
            if (window.id.value > current && (!next || window.id.value < next->id.value)) next = &window;
        }
    }
    if (!next) next = first;
    if (!next || next->focused || !manager_.raise_and_focus(next->id, next->owner)) return false;
    invalidate(*next);
    return true;
}

bool service::focus_window(session_token token, window_id id) {
    auto* item = find(token);
    if (!item) return false;
    const auto* focused = manager_.get(manager_.focused());
    if (!item->launch_activation && (!focused || focused->owner != item->owner)) return false;
    if (!manager_.raise_and_focus(id, item->owner)) return false;
    item->launch_activation = false;
    invalidate(*manager_.get(id));
    return true;
}

bool service::accept_frame(session_token token, window_id id, u64 frame_serial,
                           const dirty_rect* damage, u32 damage_count) {
    auto* item = find(token);
    if (!item || (surfaces_ && !item->staging_for(id)) ||
        !manager_.accept_frame(id, item->owner, frame_serial)) return false;
    const auto* window = manager_.get(id);
    if (surfaces_) {
        const auto& stage = staging_[item - sessions_];
        for (u32 y = 0; y < window->height; ++y) {
            if (!stage.written[y]) continue;
            const u32 base = y * surface_stride;
            copy_row(item->target->pixels + base, stage.pixels + base, window->width);
        }
        item->target = nullptr;
    }
    if (window && window->visible) {
        if (damage_count == 0) invalidate(*window);
        else for (u32 i = 0; i < damage_count; ++i)
            invalidate(i64(window->x) + damage[i].x, i64(window->y) + damage[i].y,
                       damage[i].width, damage[i].height);
    }
    return true;
}

bool service::begin_frame(session_token token, window_id id) {
    auto* item = find(token);
    const auto* window = manager_.get(id);
    if (!item || item->target || !window || window->owner != item->owner || !surfaces_) return false;
    for (u32 i = 0; i < surface_capacity; ++i) {
        if (surfaces_[i].id != id) continue;
        item->target = &surfaces_[i];
        auto& stage = staging_[item - sessions_];
        for (u32 y = 0; y < window->height; ++y) stage.written[y] = false;
        return true;
    }
    return false;
}

bool service::cancel_frame(session_token token, window_id id) {
    auto* item = find(token);
    if (!item || !item->staging_for(id)) return false;
    item->target = nullptr;
    return true;
}

bool service::write_tile(session_token token, window_id id, const tile_payload& tile,
                         const u8* pixels, u32 length) {
    const auto* owner_session = find(token);
    const auto* window = manager_.get(id);
    if (!owner_session || !owner_session->staging_for(id) || !window ||
        window->owner != owner_session->owner || !pixels ||
        tile.width == 0 || tile.height == 0 || tile.x > window->width || tile.y > window->height ||
        tile.width > window->width - tile.x || tile.height > window->height - tile.y ||
        tile.reserved != 0 || u64(tile.width) * tile.height * 4 != length) return false;
    // Validate the complete tile before changing any staging pixels.
    for (u32 offset = 0; offset < length; offset += 4) {
        const u8 alpha = pixels[offset + 3];
        if (pixels[offset] > alpha || pixels[offset + 1] > alpha || pixels[offset + 2] > alpha)
            return false;
    }
    auto& stage = staging_[owner_session - sessions_];
    for (u32 row = 0; row < tile.height; ++row) {
        const u32 y = tile.y + row;
        const u32 base = y * surface_stride;
        // Only a first partial write needs old pixels. Every staged row is
        // fully initialized for this window before it can be committed.
        if (!stage.written[y] && tile.width != window->width)
            copy_row(stage.pixels + base, owner_session->target->pixels + base, window->width);
        for (u32 column = 0; column < tile.width; ++column) {
            const u32 source = (row * tile.width + column) * 4;
            const u32 pixel = u32(pixels[source]) | (u32(pixels[source + 1]) << 8) |
                              (u32(pixels[source + 2]) << 16) | (u32(pixels[source + 3]) << 24);
            stage.pixels[base + tile.x + column] = pixel;
        }
        stage.written[y] = true;
    }
    return true;
}

namespace {
void project_pointer_outside(display_event& event, const window_state& window) {
    const i64 right = static_cast<i64>(window.x) + window.width;
    const i64 bottom = static_cast<i64>(window.y) + window.height;
    if (event.x >= window.x && event.y >= window.y &&
        static_cast<i64>(event.x) < right && static_cast<i64>(event.y) < bottom) {
        if (window.x > -2147483647) event.x = window.x - 1;
        else if (window.y > -2147483647) event.y = window.y - 1;
    }
}
}

i64 service::begin_file_drag(session_token token,window_id source,const u8* bytes,u32 length) {
    const auto* owner_session=find(token);const auto* w=manager_.get(source);
    if(!owner_session||!w||w->owner!=owner_session->owner||!w->visible||pointer_capture_!=source||!(mouse_buttons_&1)||!bytes||!length||length>max_file_offer)return -2;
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

i64 service::publish_appearance(session_token token, window_id id, const appearance_payload& value) {
    const auto* shell = find(token);
    const auto* window = manager_.get(id);
    if (!shell || !window || window->owner != shell->owner || window->role != window_role::desktop ||
        !(shell->capabilities & capability_appearance) || !(shell->capabilities & capability_shell_windows) ||
        !shell->admission || !shell->admission->desktop(shell->ticket, shell->owner)) return -2;
    if (!valid_appearance(value)) return -1;
    if (appearance_.publisher.value == token.value && appearance_.window == id &&
        appearance_.snapshot.value.scheme == value.scheme) return 0;
    if (!next_appearance_revision_) return -5;
    appearance_ = {token, id, {next_appearance_revision_++, value}};
    return 0;
}

appearance_snapshot service::appearance_for(session_token token) const {
    if (!appearance_.publisher.value) return {};
    const auto* app = find(token);
    if (!app || !(app->capabilities & capability_appearance) ||
        managed_application(appearance_.publisher, app->owner, app->ticket.generation) != app) return {};
    return appearance_.snapshot;
}

void service::clear_clipboard() {
    transfer_ = {};
    clipboard_desktop_ = {};
    published_slot_ = published_length_ = 0;
    if (clipboard_) __builtin_memset(clipboard_, 0, sizeof(*clipboard_));
}

void service::advance_clock(u64 now) {
    if (now < clipboard_clock_ || now - transfer_.started >= 15000000000ULL) transfer_ = {};
    clipboard_clock_ = now;
}

session_token service::eligible_desktop(const session& app) const {
    if (!clipboard_ || !(app.capabilities & capability_text_clipboard) || !app.admission) return {};
    for (const auto& desktop : sessions_)
        if (desktop.token.value && (desktop.capabilities & capability_shell_windows) &&
            managed_application(desktop.token, app.owner, app.ticket.generation) == &app)
            return desktop.token;
    return {};
}

void service::arm_transfer(window_id target, const input_payload& event) {
    if (!clipboard_ || (event.modifiers & 7u) != 2 || event.lost ||
        (event.code != 46 && event.code != 47)) return;
    const auto* origin = manager_.get(target);
    if (!origin || !origin->focused || !origin->visible || origin->role != window_role::normal) return;
    for (const auto& app : sessions_) {
        if (app.owner != origin->owner) continue;
        const auto desktop = eligible_desktop(app);
        if (!desktop.value) return;
        if (clipboard_desktop_.value && clipboard_desktop_.value != desktop.value) clear_clipboard();
        transfer_ = {app.token, desktop, target, event.input_sequence, manager_.focus_epoch(),
                     clipboard_clock_, 0, 0, event.code == 46, false};
        return;
    }
}

bool service::authorized_transfer(session_token token, window_id id, u64 sequence, bool writing) const {
    if (!sequence || !transfer_.delivered || transfer_.sequence != sequence || transfer_.writing != writing ||
        transfer_.client.value != token.value || transfer_.window != id ||
        manager_.focus_epoch() != transfer_.focus_epoch || manager_.focused() != id) return false;
    const auto* app = find(token);
    const auto* window = manager_.get(id);
    return app && window && window->visible && window->owner == app->owner &&
           eligible_desktop(*app).value == transfer_.desktop.value;
}

i64 service::write_clipboard(session_token token, window_id id, const clipboard_part& part,
                             const u8* bytes, u32 length) {
    if (!authorized_transfer(token, id, part.input_sequence, true)) return -2;
    if (part.total > clipboard_limit || part.offset > part.total || part.offset != transfer_.offset ||
        (part.offset && part.total != transfer_.total) || length != clipboard_amount(part.offset, part.total) ||
        (length && !bytes)) {
        transfer_ = {};
        return -1;
    }
    transfer_.total = part.total;
    auto* staged = clipboard_->bytes[1 - published_slot_];
    for (u32 i = 0; i < length; ++i) {
        if (!bytes[i]) { transfer_ = {}; return -1; }
        staged[part.offset + i] = bytes[i];
    }
    transfer_.offset += length;
    if (transfer_.offset < part.total) return 0;
    if (!text::valid(reinterpret_cast<const char*>(staged), part.total)) {
        transfer_ = {};
        return -1;
    }
    clipboard_desktop_ = transfer_.desktop;
    published_length_ = part.total;
    published_slot_ = 1 - published_slot_;
    transfer_ = {};
    return 0;
}

i64 service::read_clipboard(session_token token, window_id id, const clipboard_part& request,
                            clipboard_packet& reply, u32 capacity, u32& length) {
    length = 0;
    if (!authorized_transfer(token, id, request.input_sequence, false)) return -2;
    if (request.total || request.offset != transfer_.offset || request.offset > published_length_) return -1;
    const u32 amount = clipboard_amount(request.offset, published_length_);
    if (capacity < sizeof(clipboard_part) + amount) return -5;
    reply.part = {request.input_sequence, request.offset, published_length_};
    for (u32 i = 0; i < amount; ++i) reply.bytes[i] = clipboard_->bytes[published_slot_][request.offset + i];
    length = sizeof(clipboard_part) + amount;
    transfer_.offset += amount;
    if (transfer_.offset == published_length_) transfer_ = {};
    return 0;
}

bool service::queue_input(const display_event& source) {
    bool first_press = false;
    if (source.kind == 1 || source.kind == 4 || source.lost ||
        (source.kind == 3 && (source.buttons & ~mouse_buttons_))) transfer_ = {};
    last_modifiers_ = source.modifiers;
    if (source.kind == 4 || (source.kind == 1 && source.code == 1)) drag_ = {};
    window_id target{};
    // PS/2 Tab is 15, Alt is modifier bit 2. Once consumed, the Tab stays
    // owned here through repeats and release even if Alt is released first.
    if ((source.kind == 1 || source.kind == 2) && source.code == 15) {
        if (switching_windows_) {
            if (source.kind == 2) switching_windows_ = false;
            return true;
        }
        if (source.kind == 1 && (source.modifiers & 4)) {
            bool repeated = false;
            for (const auto& held : pressed_) repeated |= held.used && held.code == source.code;
            if (!repeated && switch_window()) {
                switching_windows_ = true;
                return true;
            }
        }
    }
    if (source.kind == 4) {
        switching_windows_ = false;
        pointer_capture_ = {};
        pointer_suppressed_ = source.buttons != 0;
        mouse_buttons_ = source.buttons;
        last_pointer_x_ = source.x;
        last_pointer_y_ = source.y;
        const auto hit = manager_.hit_test(source.x, source.y);
        pointer_target_ = hit.id.valid() ? hit.id : manager_.focused();
        for (auto& key : pressed_) key = {};
        // The display queue may have lost a release owned by any window.
        bool queued = false;
        for (u32 i = 0; i < window_table_capacity; ++i) {
            const auto* window = manager_.at(i);
            if (!window->id.valid()) continue;
            display_event sync = source;
            sync.buttons = !pointer_suppressed_ && window->id == pointer_target_ ? mouse_buttons_ : 0;
            if (window->id != pointer_target_) project_pointer_outside(sync, *window);
            queued |= enqueue_event(window->id, sync);
        }
        return queued;
    }
    if (source.kind == 3) {
        if (pointer_suppressed_) {
            // The press owner disappeared or input was lost. A held drag may
            // not migrate to the app now underneath the pointer.
            mouse_buttons_ = source.buttons;
            if (source.buttons == 0) pointer_suppressed_ = false;
            return false;
        }
        const auto hit = manager_.hit_test(source.x, source.y);
        if(drag_.active && (mouse_buttons_&1) && !(source.buttons&1)) {
            drag_.active=false;
            const auto* from=manager_.get(drag_.source);const auto* to=manager_.get(hit.id);
            if(from&&to&&from->owner!=to->owner) {
                drag_.target=hit.id;drag_.drop.x=source.x;drag_.drop.y=source.y;
                drag_.drop.modifiers=source.modifiers;drag_.result=1;
            }
        }
        const bool new_press = source.buttons != 0 && mouse_buttons_ == 0;
        if (new_press) pointer_capture_ = hit.id;
        target = pointer_capture_.valid() ? pointer_capture_ : hit.id;
        if (new_press && hit.id.valid()) {
            const auto* window = manager_.get(hit.id);
            if (window && manager_.raise_and_focus(hit.id, window->owner)) invalidate(*window);
        }
        mouse_buttons_ = source.buttons;
        last_pointer_x_ = source.x;
        last_pointer_y_ = source.y;
        // One event is routed to one window, so the previous hit window never
        // sees the coordinates that prove the pointer left it.
        if (pointer_target_.valid() && pointer_target_ != target)
            send_pointer_leave(source, pointer_target_);
        pointer_target_ = target;
        if (source.buttons == 0) pointer_capture_ = {};
    } else {
        target = manager_.focused();
        if (source.kind == 1) {
            first_press = true;
            for (const auto& key : pressed_) if (key.used && key.code == source.code) first_press = false;
            target = note_key_press(target, source.code);
        } else if (source.kind == 2) {
            const window_id pressed_at = take_press_target(source.code);
            // A release belongs to the window that took the press. When that
            // window is gone the release is dropped rather than leaked into the
            // window that inherited focus.
            if (pressed_at.valid()) {
                if (!manager_.get(pressed_at)) return false;
                target = pressed_at;
            }
        }
    }
    return enqueue_event(target, source, first_press);
}

bool service::enqueue_event(window_id target, const display_event& source, bool first_press) {
    const auto* window = manager_.get(target);
    if (!window || !window->visible) return false;
    const u32 slot = window_slot(target);
    // Report earlier drops for this window before delivering new input: the
    // resync tells the client how much input it missed and lets it drop held
    // key state, matching the display queue's own kind=4 recovery event. Only
    // synthesize when it fits for free - under sustained pressure a resync per
    // event would crowd out the very input it explains, so the count stays
    // pending until the client drains some room.
    if (slot < window_table_capacity && pending_lost_[slot] != 0 &&
        input_count_ < display_event_capacity) {
        const u32 lost = pending_lost_[slot];
        pending_lost_[slot] = 0;
        (void)put_input(target, make_resync(lost, target));
    }
    input_payload payload = make_payload(source);
    payload.input_sequence = assign_sequence(target, source.sequence);
    if (!put_input(target, payload)) return false;
    if (first_press) arm_transfer(target, payload);
    return true;
}

// Resync payloads reuse the pointer branch of the client, so they carry the
// last known pointer state instead of zeros to avoid fake enter/leave events.
input_payload service::make_resync(u32 lost, window_id target) {
    input_payload sync{};
    sync.kind = input_kind::resync;
    sync.lost = lost;
    sync.x = last_pointer_x_;
    sync.y = last_pointer_y_;
    sync.modifiers = last_modifiers_;
    sync.buttons = !pointer_suppressed_ && pointer_target_ == target ? mouse_buttons_ : 0;
    sync.input_sequence = assign_sequence(target, 1);
    return sync;
}

// Clients learn about drops as soon as they drain their queue, even when no
// further input arrives for the affected window.
void service::flush_pending_resyncs() {
    for (u32 slot = 0; slot < window_table_capacity && input_count_ < display_event_capacity; ++slot) {
        if (pending_lost_[slot] == 0) continue;
        const auto* window = manager_.at(slot);
        if (!window || !window->id.valid()) { pending_lost_[slot] = 0; continue; }
        const u32 lost = pending_lost_[slot];
        pending_lost_[slot] = 0;
        (void)put_input(window->id, make_resync(lost, window->id));
    }
}

u32 service::window_slot(window_id id) const {
    if (!id.valid()) return window_table_capacity;
    for (u32 i = 0; i < window_table_capacity; ++i) {
        const auto* window = manager_.at(i);
        if (window && window->id == id) return i;
    }
    return window_table_capacity;
}

// Input sequences stay strictly increasing per window even when the router
// injects a synthetic event between two display events.
u64 service::assign_sequence(window_id target, u64 preferred) {
    const u32 slot = window_slot(target);
    if (slot >= window_table_capacity) return preferred;
    const u64 assigned = next_sequence_[slot] > preferred ? next_sequence_[slot] : preferred;
    next_sequence_[slot] = assigned + 1;
    return assigned;
}

void service::record_loss(window_id target, u32 count) {
    if (transfer_.window == target) transfer_ = {};
    const u32 slot = window_slot(target);
    if (slot >= window_table_capacity) return;   // window gone: nobody to notify
    const u32 current = pending_lost_[slot];
    pending_lost_[slot] = current > 0xffffffffu - count ? 0xffffffffu : current + count;
}

service::queued_input service::remove_input(u32 offset) {
    const queued_input removed = inputs_[(input_head_ + offset) % display_event_capacity];
    for (u32 move = offset; move + 1 < input_count_; ++move) {
        const u32 destination = (input_head_ + move) % display_event_capacity;
        const u32 next = (input_head_ + move + 1) % display_event_capacity;
        inputs_[destination] = inputs_[next];
    }
    inputs_[(input_head_ + input_count_ - 1) % display_event_capacity] = {};
    --input_count_;
    return removed;
}

bool service::evict_input(u64 owner) {
    // A busy client replaces its own oldest event once it has its fair share.
    // A newcomer below that share reclaims an entry from the largest borrower.
    // Thus unused space is useful without allowing one app's burst to erase
    // another app's reserved key/release events. The shared ring stays bounded.
    u32 owner_count = 0, largest_count = 0;
    u64 largest_owner = owner;
    for (const auto& item : sessions_) {
        if (item.token.value == 0) continue;
        u32 count = 0;
        for (u32 offset = 0; offset < input_count_; ++offset)
            if (inputs_[(input_head_ + offset) % display_event_capacity].owner == item.owner) ++count;
        if (item.owner == owner) owner_count = count;
        if (count > largest_count) { largest_count = count; largest_owner = item.owner; }
    }
    const u64 victim_owner = owner_count >= input_session_reservation ? owner : largest_owner;
    u32 offset = 0;
    while (offset < input_count_) {
        const auto& entry = inputs_[(input_head_ + offset) % display_event_capacity];
        if (entry.owner == victim_owner && entry.payload.kind != input_kind::close) break;
        ++offset;
    }
    if (offset == input_count_) return false;
    const queued_input evicted = remove_input(offset);
    // A dropped resync only means the report has to be regenerated; counting
    // it as a lost event would inflate the number the client eventually sees.
    const u32 carried = evicted.payload.lost;
    const u32 count = evicted.payload.kind == input_kind::resync ? carried : carried + 1;
    if (count != 0) record_loss(evicted.target, count);
    return true;
}

bool service::put_input(window_id target, const input_payload& payload) {
    const auto* window = manager_.get(target);
    if (!window) return false;
    if (input_count_ == display_event_capacity) {
        if (!evict_input(window->owner)) return false;
        count_pressure(input_queue_evictions_);
    }
    const u32 tail = (input_head_ + input_count_) % display_event_capacity;
    inputs_[tail] = {target, payload, window->owner, true};
    ++input_count_;
    return true;
}

void service::purge_input(window_id target, bool keep_close) {
    const u32 slot = window_slot(target);
    if (slot < window_table_capacity) pending_lost_[slot] = 0;
    if (!target.valid() || input_count_ == 0) return;
    u32 count = 0;
    for (u32 offset = 0; offset < input_count_; ++offset) {
        const u32 index = (input_head_ + offset) % display_event_capacity;
        if (inputs_[index].ready && inputs_[index].target == target &&
            !(keep_close && inputs_[index].payload.kind == input_kind::close)) continue;
        const u32 tail = (input_head_ + count) % display_event_capacity;
        if (tail != index) inputs_[tail] = inputs_[index];
        ++count;
    }
    for (u32 i = count; i < input_count_; ++i)
        inputs_[(input_head_ + i) % display_event_capacity] = {};
    input_count_ = count;
}

void service::reset_window_state(window_id id) {
    const u32 slot = window_slot(id);
    if (slot >= window_table_capacity) return;
    pending_lost_[slot] = 0;
    next_sequence_[slot] = 0;
}

// Called right after a window disappears: its queued input can never be
// delivered, and its slot may be reused by the next window. Pressed-key
// entries are kept so a later release is dropped instead of falling through
// to the window that inherited focus.
void service::release_window(window_id id, u32 slot) {
    if (appearance_.window == id) appearance_ = {};
    if (drag_.source == id || drag_.target == id) drag_ = {};
    if (pointer_target_ == id) pointer_target_ = {};
    if (pointer_capture_ == id) {
        pointer_capture_ = {};
        pointer_suppressed_ = mouse_buttons_ != 0;
    }
    purge_input(id);
    if (slot < window_table_capacity) {
        pending_lost_[slot] = 0;
        next_sequence_[slot] = 0;
    }
}

window_id service::note_key_press(window_id target, u32 code) {
    if (!target.valid()) return {};
    // PS/2 auto-repeat belongs to the original press until its release.
    for (auto& item : pressed_)
        if (item.used && item.code == code) return item.target;
    for (auto& item : pressed_)
        if (!item.used) { item = {code, target, true}; return target; }
    // More keys held than tracked slots: recycle the oldest entry.
    pressed_[pressed_next_] = {code, target, true};
    pressed_next_ = (pressed_next_ + 1) % pressed_key_capacity;
    return target;
}

window_id service::take_press_target(u32 code) {
    for (auto& item : pressed_) {
        if (!item.used || item.code != code) continue;
        const window_id target = item.target;
        item = {};
        return target;
    }
    return {};
}

void service::send_pointer_leave(const display_event& source, window_id old_target) {
    const auto* old_window = manager_.get(old_target);
    if (!old_window || !old_window->visible) return;   // destroyed or hidden: no recipient
    display_event leave = source;
    leave.buttons = 0;
    project_pointer_outside(leave, *old_window);
    (void)enqueue_event(old_target, leave);
}

bool service::take_input(session_token token, window_id target, input_payload& event) {
    const auto* owner_session = find(token);
    const auto* target_window = manager_.get(target);
    if (!owner_session || !target_window || target_window->owner != owner_session->owner) return false;
    flush_pending_resyncs();
    for (u32 offset = 0; offset < input_count_; ++offset) {
        const u32 index = (input_head_ + offset) % display_event_capacity;
        if (!inputs_[index].ready || inputs_[index].target != target) continue;
        event = remove_input(offset).payload;
        if (event.kind == input_kind::key_press && transfer_.client.value == token.value &&
            transfer_.window == target && transfer_.sequence == event.input_sequence)
            transfer_.delivered = true;
        return true;
    }
    return false;
}

bool service::compose(u32* destination, u32 width, u32 height, u32 background) {
    return compose_region(destination, width, height, background, {0, 0, width, height});
}

bool service::compose_region(u32* destination, u32 width, u32 height, u32 background,
                             const dirty_rect& region) {
    if (!surfaces_) return false;
    surface_view views[surface_capacity]{};
    u32 count = 0;
    for (u32 i = 0; i < surface_capacity; ++i) {
        const auto* window = manager_.get(surfaces_[i].id);
        if (!window) continue;
        views[count++] = {window->id, surfaces_[i].pixels, window->width, window->height,
                          surface_stride * 4};
    }
    return compositor_.compose_region(manager_, views, count, destination, width, height, background, region);
}

} // namespace xos::interactium
