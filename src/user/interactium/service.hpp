// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#pragma once

#include "admission.hpp"
#include "window_manager.hpp"
#include <xos/display_abi.hpp>

namespace xos::interactium {

// Pixel storage is a separate first-version rendering budget from the window
// quota: only this many windows hold drawable surfaces at once.
inline constexpr u32 surface_capacity = max_windows_per_session;
inline constexpr u32 reserved_surfaces_per_session = 1;
inline constexpr u32 single_session_surface_limit =
    surface_capacity - (max_sessions - 1) * reserved_surfaces_per_session;
static_assert(surface_capacity >= max_sessions * reserved_surfaces_per_session);
inline constexpr u32 surface_stride = 800;
inline constexpr u32 surface_rows = 600;
inline constexpr u32 surface_pixels = surface_stride * surface_rows;
inline constexpr u32 pressed_key_capacity = 16;
// Sessions may borrow idle queue space. Under pressure each admitted session
// can retain this many entries without another session evicting them.
inline constexpr u32 input_session_reservation = display_event_capacity / max_sessions;
static_assert(input_session_reservation != 0);

struct surface_buffer {
    window_id id{};
    u32 pixels[surface_pixels]{};
};

// A session can stage one frame at a time, even if it owns several windows.
struct staging_buffer {
    u32 pixels[surface_pixels]{};
    bool written[surface_rows]{};
};

struct surface_pool {
    surface_buffer fronts[surface_capacity]{};
    staging_buffer staging[max_sessions]{};
};

struct session_token { u64 value = 0; };

// Production keeps the published and pending UTF-8 snapshots outside its stack.
struct clipboard_storage {
    u8 bytes[2][clipboard_limit];
};

// Producer-local observation. Read only from the service's serialized event
// loop; this is not a client reply or a reservation of any resource.
struct resource_observation {
    struct occupancy { u32 used = 0, limit = 0; };
    occupancy sessions{}, windows{}, drawable_surfaces{}, input_queue{};
    u32 windows_per_session = 0;
    u64 pending_input_loss = 0;
    u64 session_capacity_denials = 0;
    u64 window_capacity_denials = 0;
    u64 surface_capacity_denials = 0;
    u64 input_queue_evictions = 0;
};

// Policy shared by the deployed endpoint loop. It authenticates every operation
// against an owner-bound session before forwarding it to the window model.
class service {
    struct session {
        session_token token{};
        u64 owner = 0;
        bool launch_activation = false;
        u32 capabilities = 0;
        const admission_table* admission = nullptr;
        admission_ticket ticket{};
        surface_buffer* target = nullptr;

        bool staging_for(window_id id) const { return target && target->id == id; }
    };
    session sessions_[max_sessions]{};
    u64 next_session_ = 1;
    struct appearance_publication {
        session_token publisher;
        window_id window;
        appearance_snapshot snapshot;
    } appearance_{};
    u64 next_appearance_revision_ = 1;
    clipboard_storage* clipboard_ = nullptr;
    u32 published_slot_ = 0, published_length_ = 0;
    session_token clipboard_desktop_{};
    u64 clipboard_clock_ = 0;
    struct transfer {
        session_token client, desktop;
        window_id window;
        u64 sequence, focus_epoch, started;
        u32 offset, total;
        bool writing, delivered;
    } transfer_{};
    session_token eligible_desktop(const session& app) const;
    bool authorized_transfer(session_token token, window_id id, u64 sequence, bool writing) const;
    void arm_transfer(window_id target, const input_payload& event);
    void clear_clipboard();
    window_manager manager_{};
    compositor compositor_;
    surface_buffer* surfaces_ = nullptr;
    staging_buffer* staging_ = nullptr;
    struct queued_input {
        window_id target{};
        input_payload payload{};
        u64 owner = 0;
        bool ready = false;
    };
    queued_input inputs_[display_event_capacity]{};
    u32 input_head_ = 0;
    u32 input_count_ = 0;
    u64 session_capacity_denials_ = 0;
    u64 window_capacity_denials_ = 0;
    u64 surface_capacity_denials_ = 0;
    u64 input_queue_evictions_ = 0;
    u32 mouse_buttons_ = 0;
    struct file_drag {
        window_id source{}, target{};
        file_drop_payload drop{};
        bool active = false, delivered = false;
        i64 result = 0;
    } drag_{};
    u64 next_drag_ = 1;
    cursor_shape cursor_shape_ = cursor_shape::arrow;
    bool damaged_ = false;
    dirty_rect damage_{};
    // Input state the router keeps so recovered or redirected events stay
    // consistent with what each client window last observed.
    window_id pointer_target_{};
    window_id pointer_capture_{};
    bool pointer_suppressed_ = false;
    i32 last_pointer_x_ = -1000000;
    i32 last_pointer_y_ = -1000000;
    u32 last_modifiers_ = 0;
    u32 pending_lost_[window_table_capacity]{};
    u64 next_sequence_[window_table_capacity]{};
    struct pressed_key { u32 code = 0; window_id target{}; bool used = false; };
    pressed_key pressed_[pressed_key_capacity]{};
    bool switching_windows_ = false;
    bool switch_window();
    u32 pressed_next_ = 0;

    const session* find(session_token token) const;
    session* find(session_token token);
    const session* managed_application(session_token desktop, u64 pid, u64 generation) const;
    void hide_window(window_id id);
    u32 window_slot(window_id id) const;
    u64 assign_sequence(window_id target, u64 preferred);
    void record_loss(window_id target, u32 count);
    queued_input remove_input(u32 offset);
    bool evict_input(u64 owner);
    bool put_input(window_id target, const input_payload& payload);
    bool enqueue_event(window_id target, const display_event& source, bool first_press = false);
    input_payload make_resync(u32 lost, window_id target);
    void flush_pending_resyncs();
    void purge_input(window_id target, bool keep_close = false);
    void reset_window_state(window_id id);
    void release_window(window_id id, u32 slot);
    window_id note_key_press(window_id target, u32 code);
    window_id take_press_target(u32 code);
    void send_pointer_leave(const display_event& source, window_id old_target);
    void invalidate(const window_state& window);

public:
    service() : compositor_(manager_) {}
    explicit service(surface_pool& pool)
        : compositor_(manager_), surfaces_(pool.fronts), staging_(pool.staging) {}

    void attach_clipboard(clipboard_storage& storage) { clipboard_ = &storage; clear_clipboard(); }
    bool has_clipboard() const { return clipboard_ != nullptr; }
    i64 publish_appearance(session_token token, window_id id, const appearance_payload& value);
    appearance_snapshot appearance_for(session_token token) const;
    void advance_clock(u64 now);
    i64 write_clipboard(session_token token, window_id id, const clipboard_part& part, const u8* bytes, u32 length);
    i64 read_clipboard(session_token token, window_id id, const clipboard_part& request,
                       clipboard_packet& reply, u32 capacity, u32& length);
    resource_observation observe_resources() const;

    session_token connect(u64 owner, bool launch_activation = true, u32 capabilities = 0,
                          const admission_table* admission = nullptr, admission_ticket ticket = {});
    bool application_windows(session_token desktop, const application_windows_payload& request,
                             application_windows_reply& reply) const;
    i64 manage_window(session_token desktop, window_id id, const manage_window_payload& request);
    bool disconnect(session_token token);
    window_id create_window(session_token token, const create_window_payload& request);
    bool destroy_window(session_token token, window_id id);
    bool configure_window(session_token token, window_id id, const configure_payload& request);
    bool focus_window(session_token token, window_id id);
    bool accept_frame(session_token token, window_id id, u64 frame_serial,
                      const dirty_rect* damage = nullptr, u32 damage_count = 0);
    bool begin_frame(session_token token, window_id id);
    bool cancel_frame(session_token token, window_id id);
    bool write_tile(session_token token, window_id id, const tile_payload& tile,
                    const u8* pixels, u32 length);
    bool queue_input(const display_event& event);
    bool take_input(session_token token, window_id target, input_payload& event);
    i64 begin_file_drag(session_token token, window_id source, const u8* bytes, u32 length);
    i64 cancel_file_drag(session_token token, window_id source);
    i64 file_drag_status(session_token token, window_id source) const;
    bool take_file_drop(session_token token, window_id target, file_drop_payload& drop);
    i64 complete_file_drop(session_token token, window_id target, u64 serial, i64 result);
    cursor_shape current_cursor_shape() const { return cursor_shape_; }
    void set_cursor_shape(cursor_shape shape) { cursor_shape_ = shape; }
    void invalidate(i64 x, i64 y, u32 width, u32 height);
    bool take_damage(dirty_rect& region) {
        if (!damaged_) return false;
        region = damage_; damage_ = {}; damaged_ = false; return true;
    }
    bool take_damage() { dirty_rect region{}; return take_damage(region); }
    hit_result hit_test(i32 x, i32 y) const { return manager_.hit_test(x, y); }
    const window_state* window_at(u32 index) const { return manager_.at(index); }
    const window_state* get_window(window_id id) const { return manager_.get(id); }
    bool compose(const surface_view* surfaces, u32 surface_count, u32* destination,
                 u32 width, u32 height, u32 background) {
        return compositor_.compose(manager_, surfaces, surface_count, destination,
                                   width, height, background);
    }
    bool compose(u32* destination, u32 width, u32 height, u32 background);
    bool compose_region(u32* destination, u32 width, u32 height, u32 background,
                        const dirty_rect& region);
    u32 rebuild() { return compositor_.rebuild(); }
    const composition_item* composition() const { return compositor_.items(); }
};

} // namespace xos::interactium
