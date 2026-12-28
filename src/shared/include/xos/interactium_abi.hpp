// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#pragma once

#include <xos/abi_types.hpp>

// Interactium is a userspace protocol. It deliberately allocates no syscall
// number: the transport is supplied by the endpoint/IPC work that follows.
namespace xos::interactium {

inline constexpr u32 protocol_version = 1;
inline constexpr u32 max_windows_per_session = 8;
inline constexpr u32 max_dirty_rects = 16;
inline constexpr u32 capability_shared_tiles = 1u << 0;
inline constexpr u32 capability_shell_windows = 1u << 1;
inline constexpr u32 capability_close_event = 1u << 2;
inline constexpr u32 capability_input_state = 1u << 3;
inline constexpr u32 capability_text_clipboard = 1u << 4;
inline constexpr u32 capability_appearance = 1u << 5;
inline constexpr u32 known_capabilities = capability_shared_tiles | capability_shell_windows |
                                          capability_close_event | capability_input_state |
                                          capability_text_clipboard | capability_appearance;
inline constexpr u32 shared_buffer_bytes = 65536;

enum class message_type : u32 {
    hello = 1,
    hello_reply = 2,
    create_window = 3,
    destroy_window = 4,
    configure = 5,
    begin_frame = 6,
    write_tile = 7,
    commit_frame = 8,
    cancel_frame = 9,
    input = 10,
    focus = 11,
    close_request = 12,
    disconnect = 13,
    ack = 14,
    acquire_shared_buffer = 15,
    write_shared_tile = 16,
    release_shared_buffer = 17,
    file_drag_begin = 18,
    file_drag_cancel = 19,
    file_drop_poll = 20,
    file_drag_status = 21,
    file_drop_complete = 22,
    cursor_shape = 24,
    application_windows = 25,
    manage_window = 26,
    input_state = 27,
    clipboard_write = 28,
    clipboard_read = 29,
    publish_appearance = 30,
    input_appearance = 31,
};

enum class cursor_shape : u32 {
    arrow = 0,
    left = 1,
    hover = 2,
    background_running = 3,
    busy = 4,
    unavailable = 5,
    move = 6,
    left_right = 7,
    up_down = 8,
    left_angled = 9,
    right_angled = 10,
    zoom_in = 11,
    zoom_out = 12,
};

enum class window_role : u32 { normal = 0, overlay = 1, desktop = 2 };
enum class pixel_format : u32 { argb8888_premultiplied = 1 };
enum class input_kind : u32 { key_press = 1, key_release = 2, pointer = 3, resync = 4, pointer_motion = 5, close = 6 };

enum wire_flags : u32 {
    flag_none = 0,
    flag_visible = 1u << 0,
    flag_active = 1u << 1,
    flag_opaque = 1u << 2,
};

// Every message starts with this fixed-width, little-endian header. Payloads
// are copied by the transport; no message contains a client virtual address.
struct wire_header {
    u32 version;
    u32 size;
    message_type type;
    u32 flags;
    u64 sequence;
    u64 session;
    u64 object;
    u32 payload_length;
    u32 reserved;
};

struct hello_payload {
    u32 client_version;
    u32 capabilities;
    u32 requested_width;
    u32 requested_height;
};

struct hello_reply_payload {
    u32 server_version;
    u32 capabilities;
    u32 screen_width;
    u32 screen_height;
    u64 session_epoch;
    u64 reserved;
};

struct create_window_payload {
    i32 x;
    i32 y;
    u32 width;
    u32 height;
    window_role role;
    u32 title_length;
    u32 reserved;
};

struct configure_payload {
    u64 configure_serial;
    i32 x;
    i32 y;
    u32 width;
    u32 height;
    u32 flags;
    u32 reserved;
};

struct frame_payload {
    u64 frame_serial;
    u32 width;
    u32 height;
    u32 stride;
    pixel_format format;
    u64 bytes;
};

struct tile_payload {
    u64 frame_serial;
    u32 x;
    u32 y;
    u32 width;
    u32 height;
    u32 source_offset;
    u32 source_length;
    u32 reserved;
};

// Explicitly negotiated upload storage. The service creates and owns this
// revocable grant; the authenticated client receives only read/write mapping.
// It is valid only for this connected session and is never a client pointer.
struct shared_buffer_payload { u64 grant_handle; u32 bytes; u32 reserved; };
struct shared_tile_payload {
    tile_payload tile;
    u64 buffer_token;
    u32 buffer_offset;
    u32 reserved;
};

struct commit_payload {
    u64 frame_serial;
    u32 dirty_rect_count;
    u32 flags;
};

struct dirty_rect { u32 x, y, width, height; };

struct input_payload {
    u64 input_sequence;
    input_kind kind;
    u32 code;
    u32 modifiers;
    u32 buttons;
    i32 x;
    i32 y;
    i32 dx;
    i32 dy;
    u32 lost;
};

inline constexpr u32 input_focused = 1u << 0;
inline constexpr u32 input_present = 1u << 1;
struct input_state_reply {
    u32 flags, reserved;
    input_payload event;
};
static_assert(sizeof(input_state_reply) == 56);

enum class appearance_scheme : u32 { midnight = 0, daybreak = 1 };
struct appearance_payload { appearance_scheme scheme; u32 reserved; };
struct appearance_snapshot { u64 revision; appearance_payload value; };
struct input_appearance_reply { input_state_reply input; appearance_snapshot appearance; };
inline constexpr bool valid_appearance(const appearance_payload& value) {
    return !value.reserved && (value.scheme == appearance_scheme::midnight ||
                               value.scheme == appearance_scheme::daybreak);
}
static_assert(sizeof(appearance_payload) == 8 && sizeof(appearance_snapshot) == 16);
static_assert(sizeof(input_appearance_reply) == 72);

inline constexpr u32 clipboard_limit = 1u << 20;
struct clipboard_part {
    u64 input_sequence;
    u32 offset, total;
};
static_assert(sizeof(clipboard_part) == 16);
inline constexpr u32 clipboard_chunk = 4096 - sizeof(wire_header) - sizeof(clipboard_part);
inline constexpr u32 clipboard_amount(u32 offset, u32 total) {
    return offset >= total ? 0 : (total - offset < clipboard_chunk ? total - offset : clipboard_chunk);
}
struct clipboard_packet {
    clipboard_part part;
    u8 bytes[clipboard_chunk];
};
static_assert(sizeof(clipboard_packet) + sizeof(wire_header) == 4096);

enum class window_action : u32 { activate = 1, minimize = 2, restore = 3, request_close = 4 };
inline constexpr u32 window_visible = 1u << 0;
inline constexpr u32 window_active = 1u << 1;
inline constexpr u32 window_minimized = 1u << 2;
inline constexpr u32 window_accepts_close = 1u << 3;

struct application_windows_payload { u64 pid, generation; };
struct application_window {
    u64 object;
    i32 x, y;
    u32 width, height, flags, reserved;
};
struct application_windows_reply {
    u32 count, reserved;
    application_window windows[max_windows_per_session];
};
struct manage_window_payload { u64 pid, generation; window_action action; u32 reserved; };
static_assert(sizeof(application_windows_payload) == 16 && sizeof(application_window) == 32);
static_assert(sizeof(application_windows_reply) == 264 && sizeof(manage_window_payload) == 24);

struct close_payload { u32 reason; u32 reserved; };
struct cursor_shape_payload { cursor_shape shape; u32 reserved; };
// Bounded file-reference offer; no client addresses or file bytes on the wire.
inline constexpr u32 max_file_offer = 3072;
struct file_drop_payload {
    u64 serial;
    i32 x, y;
    u32 modifiers;
    u32 length;
    u8 offer[max_file_offer];
};
static_assert(sizeof(file_drop_payload) == 3096);

struct status_payload { i64 result; };

static_assert(sizeof(wire_header) == 48);
static_assert(sizeof(hello_payload) == 16 && sizeof(hello_reply_payload) == 32);
static_assert(sizeof(create_window_payload) == 28 && sizeof(configure_payload) == 32);
static_assert(sizeof(frame_payload) == 32 && sizeof(tile_payload) == 40);
static_assert(sizeof(shared_buffer_payload) == 16 && sizeof(shared_tile_payload) == 56);
static_assert(sizeof(commit_payload) == 16 && sizeof(dirty_rect) == 16);
static_assert(sizeof(input_payload) == 48 && sizeof(close_payload) == 8);
static_assert(sizeof(status_payload) == 8);

} // namespace xos::interactium
