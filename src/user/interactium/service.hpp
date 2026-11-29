// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "window_manager.hpp"
#include <xos/display_abi.hpp>

namespace xos::interactium {

inline constexpr u32 max_sessions = 4;
inline constexpr u32 surface_capacity = max_windows_per_session;
inline constexpr u32 surface_stride = 800;
inline constexpr u32 surface_pixels = surface_stride * 600;

struct surface_buffer {
    window_id id{};
    u32 pixels[surface_pixels]{};
};

struct session_token { u64 value = 0; };

// Policy shell for the future endpoint loop. It authenticates every operation
// against an owner-bound session before forwarding it to the window model.
class service {
    struct session { session_token token{}; u64 owner = 0; };
    session sessions_[max_sessions]{};
    u64 next_session_ = 1;
    window_manager manager_{};
    compositor compositor_;
    surface_buffer* surfaces_ = nullptr;
    struct queued_input { window_id target{}; input_payload payload{}; bool ready = false; };
    queued_input inputs_[display_event_capacity]{};
    u32 input_head_ = 0;
    u32 input_count_ = 0;
    u32 mouse_buttons_ = 0;
    window_id pointer_grab_{};
    struct file_drag {
        window_id source{}, target{};
        file_drop_payload drop{};
        bool active = false, delivered = false;
        i64 result = 0;
    } drag_{};
    u64 next_drag_ = 1;
    bool damaged_ = false;
    dirty_rect damage_[max_dirty_rects]{};
    u32 damage_count_ = 0;
    cursor_shape cursor_shape_ = cursor_shape::arrow;

    const session* find(session_token token) const;
    session* find(session_token token);
    void mark_damage(i32 x, i32 y, u32 width, u32 height);
    void mark_damage(const window_state& window);

public:
    explicit service(surface_buffer* surfaces = nullptr) : compositor_(manager_), surfaces_(surfaces) {}

    session_token connect(u64 owner);
    bool disconnect(session_token token);
    window_id create_window(session_token token, const create_window_payload& request);
    bool destroy_window(session_token token, window_id id);
    bool configure_window(session_token token, window_id id, const configure_payload& request);
    bool focus_window(session_token token, window_id id);
    bool accept_frame(session_token token, window_id id, u64 frame_serial);
    bool write_tile(session_token token, window_id id, const tile_payload& tile,
                    const u8* pixels, u32 length);
    bool write_frame_batch(session_token token, window_id id, const frame_batch_payload& batch,
                           const u8* pixels, u32 length);
    bool queue_input(const display_event& event);
    bool set_cursor_shape(cursor_shape shape) { if (cursor_shape_ == shape) return true; cursor_shape_ = shape; damaged_ = true; return true; }
    cursor_shape current_cursor_shape() const { return cursor_shape_; }
    bool take_input(session_token token, window_id target, input_payload& event);
    i64 begin_file_drag(session_token token, window_id source, const u8* bytes, u32 length);
    i64 cancel_file_drag(session_token token, window_id source);
    i64 file_drag_status(session_token token, window_id source) const;
    bool take_file_drop(session_token token, window_id target, file_drop_payload& drop);
    i64 complete_file_drop(session_token token, window_id target, u64 serial, i64 result);
    bool take_damage() {
        const bool result = damaged_;
        damaged_ = false;
        damage_count_ = 0;
        return result;
    }
    u32 take_damage(dirty_rect* output, u32 capacity);
    hit_result hit_test(i32 x, i32 y) const { return manager_.hit_test(x, y); }
    const window_state* window_at(u32 index) const { return manager_.at(index); }
    const window_state* get_window(window_id id) const { return manager_.get(id); }
    bool compose(const surface_view* surfaces, u32 surface_count, u32* destination,
                 u32 width, u32 height, u32 background) {
        return compositor_.compose(manager_, surfaces, surface_count, destination,
                                   width, height, background);
    }
    bool compose(u32* destination, u32 width, u32 height, u32 background);
    bool compose_damage(u32* destination, u32 width, u32 height, u32 background,
                        const dirty_rect* regions, u32 region_count);
    u32 rebuild() { return compositor_.rebuild(); }
    const composition_item* composition() const { return compositor_.items(); }
};

} // namespace xos::interactium
