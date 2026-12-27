// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include "window_manager.hpp"

namespace xos::interactium {

namespace {
u32 owner_window_count(const window_state* windows, u32 capacity, u64 owner) {
    u32 count = 0;
    for (u32 i = 0; i < capacity; ++i)
        if (windows[i].id.valid() && windows[i].owner == owner) ++count;
    return count;
}
}

// Slots are zero-initialized, so an invalid id must never match an empty slot.
window_state* window_manager::find_mut(window_id id) {
    if (!id.valid()) return nullptr;
    for (auto& window : windows_) {
        if (window.id == id) return &window;
    }
    return nullptr;
}

const window_state* window_manager::find(window_id id) const {
    if (!id.valid()) return nullptr;
    for (const auto& window : windows_) {
        if (window.id == id) return &window;
    }
    return nullptr;
}

void window_manager::refocus_top() {
    ++focus_epoch_;
    for (auto& window : windows_) window.focused = false;
    focused_ = {};
    const window_state* best = nullptr;
    for (const auto& window : windows_) {
        if (!window.id.valid() || !window.visible) continue;
        if (!best || window.z_order > best->z_order) best = &window;
    }
    if (!best) return;
    focused_ = best->id;
    if (auto* focused_window = find_mut(best->id)) focused_window->focused = true;
}

window_id window_manager::create(u64 owner, const create_window_payload& request,
                                 bool* capacity_exhausted) {
    if (capacity_exhausted) *capacity_exhausted = false;
    if (owner == 0 || request.width == 0 || request.height == 0 ||
        request.width > 800 || request.height > 600 ||
        request.role > window_role::desktop || request.title_length != 0 || request.reserved != 0) return {};
    // Each session gets its own window quota; table slots are shared.
    if (owner_window_count(windows_, window_table_capacity, owner) >= max_windows_per_session) {
        if (capacity_exhausted) *capacity_exhausted = true;
        return {};
    }
    for (auto& window : windows_) {
        if (!window.id.valid()) {
            window = {};
            window.id = {next_id_++};
            if (window.id.value == 0) window.id = {next_id_++};
            window.owner = owner;
            window.x = request.x;
            window.y = request.y;
            window.width = request.width;
            window.height = request.height;
            window.role = request.role;
            window.z_order = window.role == window_role::desktop ? 0 : next_z_++;
            window.flags = static_cast<u32>(request.role);
            window.client_visible = window.visible = true;
            return window.id;
        }
    }
    if (capacity_exhausted) *capacity_exhausted = true;
    return {};
}

bool window_manager::destroy(window_id id, u64 owner) {
    auto* window = find_mut(id);
    if (!window || window->owner != owner) return false;
    const bool lost_focus = focused_ == id;
    *window = {};
    // Keyboard input needs a new owner as soon as the focused window is gone.
    if (lost_focus) refocus_top();
    return true;
}

bool window_manager::configure(window_id id, u64 owner, const configure_payload& request) {
    auto* window = find_mut(id);
    if (!window || window->owner != owner || request.width == 0 || request.height == 0 ||
        request.width > 800 || request.height > 600 || request.reserved != 0 ||
        (request.flags & ~u32(flag_visible)) != 0) return false;
    window->x = request.x;
    window->y = request.y;
    window->width = request.width;
    window->height = request.height;
    window->flags = request.flags;
    return true;
}

bool window_manager::set_visible(window_id id, u64 owner, bool visible) {
    auto* window = find_mut(id);
    if (!window || window->owner != owner) return false;
    window->client_visible = visible;
    window->visible = visible && !window->minimized;
    // Hiding the focused window also hands keyboard input to someone else.
    if (!window->visible && focused_ == id) refocus_top();
    return true;
}

bool window_manager::set_minimized(window_id id, u64 owner, bool minimized) {
    auto* window = find_mut(id);
    if (!window || window->owner != owner) return false;
    window->minimized = minimized;
    return set_visible(id, owner, window->client_visible);
}

bool window_manager::raise_and_focus(window_id id, u64 owner) {
    auto* window = find_mut(id);
    if (!window || window->owner != owner || !window->visible) return false;
    if (focused_ != id) ++focus_epoch_;
    for (auto& candidate : windows_) candidate.focused = false;
    if (window->role != window_role::desktop) window->z_order = next_z_++;
    window->focused = true;
    focused_ = id;
    return true;
}

bool window_manager::lower(window_id id, u64 owner) {
    auto* window = find_mut(id);
    if (!window || window->owner != owner) return false;
    for (auto& other : windows_) {
        if (other.id.valid() && other.id != id) ++other.z_order;
    }
    window->z_order = 0;
    ++next_z_;
    return true;
}

bool window_manager::accept_frame(window_id id, u64 owner, u64 frame_serial) {
    auto* window = find_mut(id);
    if (!window || window->owner != owner || frame_serial <= window->accepted_frame) return false;
    window->accepted_frame = frame_serial;
    return true;
}

u32 window_manager::destroy_owner(u64 owner) {
    if (owner == 0) return 0;
    u32 count = 0;
    bool lost_focus = false;
    for (auto& window : windows_) {
        if (window.id.valid() && window.owner == owner) {
            lost_focus |= focused_ == window.id;
            window = {};
            ++count;
        }
    }
    if (lost_focus) refocus_top();
    return count;
}

const window_state* window_manager::at(u32 index) const {
    return index < window_table_capacity ? &windows_[index] : nullptr;
}

hit_result window_manager::hit_test(i32 x, i32 y) const {
    const window_state* best = nullptr;
    for (const auto& window : windows_) {
        if (!window.id.valid() || !window.visible || x < window.x || y < window.y ||
            static_cast<i64>(x) >= static_cast<i64>(window.x) + window.width ||
            static_cast<i64>(y) >= static_cast<i64>(window.y) + window.height) continue;
        if (!best || window.z_order > best->z_order) best = &window;
    }
    if (!best) return {};
    return {best->id, x - best->x, y - best->y};
}

u32 compositor::rebuild() {
    count_ = 0;
    for (u32 i = 0; i < window_table_capacity; ++i) {
        const auto* window = manager_->at(i);
        if (!window || !window->id.valid() || !window->visible) continue;
        u32 position = count_;
        while (position != 0 && items_[position - 1].z_order > window->z_order) {
            items_[position] = items_[position - 1];
            --position;
        }
        items_[position] = {window->id, window->z_order};
        ++count_;
    }
    return count_;
}

bool compositor::compose(const window_manager& manager, const surface_view* surfaces,
                         u32 surface_count, u32* destination, u32 width, u32 height,
                         u32 background) {
    return compose_region(manager, surfaces, surface_count, destination, width, height,
                          background, {0, 0, width, height});
}

bool compositor::compose_region(const window_manager& manager, const surface_view* surfaces,
                                u32 surface_count, u32* destination, u32 width, u32 height,
                                u32 background, const dirty_rect& region) {
    if (!destination || width == 0 || height == 0 || width > 800 || height > 600 ||
        width > 0xffffffffu / height || region.width == 0 || region.height == 0 ||
        region.x >= width || region.y >= height || region.width > width - region.x ||
        region.height > height - region.y) return false;
    const i64 region_right = i64(region.x) + region.width;
    const i64 region_bottom = i64(region.y) + region.height;
    for (u32 y = region.y; y < region.y + region.height; ++y)
        for (u32 x = region.x; x < region.x + region.width; ++x)
            destination[u64(y) * width + x] = background & 0x00ffffffu;
    rebuild();
    for (u32 layer = 0; layer < count_; ++layer) {
        const auto* window = manager.get(items_[layer].id);
        if (!window) continue;
        const surface_view* surface = nullptr;
        for (u32 i = 0; i < surface_count; ++i) {
            if (surfaces[i].id == window->id) { surface = &surfaces[i]; break; }
        }
        if (!surface || !surface->pixels || surface->width != window->width ||
            surface->height != window->height || surface->stride < surface->width * 4u ||
            surface->stride % 4u != 0) return false;

        const i64 left = window->x < i64(region.x) ? region.x : window->x;
        const i64 top = window->y < i64(region.y) ? region.y : window->y;
        const i64 right = static_cast<i64>(window->x) + window->width > region_right
                              ? region_right : static_cast<i64>(window->x) + window->width;
        const i64 bottom = static_cast<i64>(window->y) + window->height > region_bottom
                               ? region_bottom : static_cast<i64>(window->y) + window->height;
        for (i64 y = top; y < bottom; ++y) {
            const u64 source_row = u64(y - window->y) * (surface->stride / 4u);
            const u64 destination_row = u64(y) * width;
            for (i64 x = left; x < right; ++x) {
                const u32 source = surface->pixels[source_row + u64(x - window->x)];
                const u32 alpha = source >> 24;
                const u32 inverse = 255u - alpha;
                const u32 target = destination[destination_row + u64(x)];
                const u32 red = ((source >> 16) & 255u) + ((((target >> 16) & 255u) * inverse + 127u) / 255u);
                const u32 green = ((source >> 8) & 255u) + ((((target >> 8) & 255u) * inverse + 127u) / 255u);
                const u32 blue = (source & 255u) + (((target & 255u) * inverse + 127u) / 255u);
                destination[destination_row + u64(x)] =
                    (red > 255u ? 255u : red) << 16 |
                    (green > 255u ? 255u : green) << 8 |
                    (blue > 255u ? 255u : blue);
            }
        }
    }
    return true;
}

} // namespace xos::interactium
