// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#pragma once
#include "x11_keyboard.hpp"
#include "x11_properties.hpp"
#include <xos/interactium_abi.hpp>

namespace xos::mwh::x11 {
// A private, single-screen X11 connection. Read wire fields bytewise: a UNIX
// stream need not respect either the request boundary or the host alignment.
inline u32 get16(const u8* p) { return p[0] | (u32(p[1]) << 8); }
inline u32 get32(const u8* p) { return get16(p) | (get16(p + 2) << 16); }
inline i32 coordinate(const u8* p) { return i32(get16(p) ^ 0x8000u) - 32768; }
inline void put16(u8* p, u32 n) {
    p[0] = u8(n);
    p[1] = u8(n >> 8);
}
inline void put32(u8* p, u32 n) {
    put16(p, n);
    put16(p + 2, n >> 16);
}
inline u32 padded(u32 n) { return (n + 3u) & ~3u; }
inline u32 values_size(u32 mask) {
    u32 n = 0;
    for (; mask; mask &= mask - 1) n += 4;
    return n;
}

// X11 on the Ubuntu reference display uses XKB's evdev keycodes. Ordinary
// set-1 keys keep their Linux number; E0 navigation keys have distinct IDs.
inline u8 keycode(u32 code) {
    if (code && code <= 88) return u8(code + 8);
    switch (code) {
    case 0x11c: return 104; // keypad Enter
    case 0x11d: return 105; // right Control
    case 0x135: return 106; // keypad Divide
    case 0x138: return 108; // right Alt
    case 0x147: return 110; // Home
    case 0x148: return 111; // Up
    case 0x149: return 112; // Page Up
    case 0x14b: return 113; // Left
    case 0x14d: return 114; // Right
    case 0x14f: return 115; // End
    case 0x150: return 116; // Down
    case 0x151: return 117; // Page Down
    case 0x152: return 118; // Insert
    case 0x153: return 119; // Delete
    default: return 0;
    }
}

inline u32 modifier_bit(u32 code) {
    switch (code) {
    case 0x2a: case 0x36: return 1; // Shift
    case 0x3a: return 2;            // Lock
    case 0x1d: case 0x11d: return 4; // Control
    case 0x38: case 0x138: return 8; // Mod1
    default: return 0;
    }
}

struct rect { u32 x, y, width, height; };
// The setup advertises LSBFirst, 24-bit TrueColor carried in 32-bit pixels.
// The high byte is padding. Use an opaque alpha for the Interactium surface.
inline void copy_z_pixmap(u32* destination, u32 stride, rect r, const u8* first, u32 pitch) {
    for (u32 y = 0; y < r.height; ++y) {
        const auto* source = first + y * pitch;
        auto* row = destination + (r.y + y) * stride + r.x;
        for (u32 x = 0; x < r.width; ++x)
            row[x] = get32(source + 4 * x) | 0xff000000u;
    }
}

inline constexpr u32 window_limit = 2;
struct window {
    u32 id;
    i32 x, y;
    u32 width, height, background, events;
    bool mapped, north_west;
    u32 buttons = 0;

    rect clip(i32 left, i32 top, u32 w, u32 h) const {
        // Origins and dimensions came from signed/unsigned 16-bit fields.
        i32 right = left + i32(w), bottom = top + i32(h);
        if (left < 0) left = 0;
        if (top < 0) top = 0;
        if (right > i32(width)) right = i32(width);
        if (bottom > i32(height)) bottom = i32(height);
        if (left >= right || top >= bottom) return {};
        return {u32(left), u32(top), u32(right - left), u32(bottom - top)};
    }
};

// Interactium preserves the north-west intersection when a window is resized.
// Keep the packed local copy consistent for subsequent partial tile uploads.
inline void align_pixels(u32* pixels, u32 width, u32 height, const window& next) {
    if (!next.north_west || width == next.width || !height || !next.height) return;
    const u32 rows = height < next.height ? height : next.height;
    if (next.width < width) {
        for (u32 y = 1; y < rows; ++y)
            for (u32 x = 0; x < next.width; ++x)
                pixels[y * next.width + x] = pixels[y * width + x];
    } else {
        for (u32 y = rows - 1; y; --y)
            for (u32 x = width; x; --x)
                pixels[y * next.width + x - 1] = pixels[y * width + x - 1];
    }
}

template<class Backend>
class connection {
    using surfaces = Backend[window_limit];
    static_assert(window_limit == 2, "Private stacking and input merging use exactly two slots");
    static constexpr u32 root = 0x100, colormap = 0x101, visual = 0x102;
    static constexpr u32 id_base = 0x200000, id_mask = 0x1fffff;
    static constexpr u32 expose = 1u << 15, structure = 1u << 17, focus_change = 1u << 21;
    static constexpr u32 pointer_motion = 1u << 6, button_motion = 1u << 13;
    static constexpr u32 supported_events = 15u | pointer_motion | button_motion |
                                            (7u << 8) | expose | structure | focus_change;
    enum error : u8 {
        bad_request = 1, bad_value = 2, bad_window = 3, bad_atom = 5, bad_match = 8,
        bad_drawable = 9, bad_alloc = 11, bad_color = 12, bad_gc = 13, bad_id = 14, bad_length = 16
    };
    struct graphics { u32 id, foreground, background; };
    window windows_[window_limit]{};
    graphics contexts_[16]{};
    atom_table atoms_{};
    property_table properties_{};
    u8 request_[16384]{}, replies_[2048]{};
    u32 used_ = 0, wanted_ = 12, queued_ = 0, sequence_ = 0;
    u32 focus_ = 0, top_ = 0, modifiers_ = 0;
    bool ready_ = false, closed_ = false;

    // Reserve before consuming a frame. A focus sample can emit four records
    // per mapped window, two focus changes and up to two lifecycle records.
    static constexpr u32 reply_budget(u8 op) {
        if (op == 4 || op == 8 || op == 10 || op == 43) return 32 * (4 * window_limit + 4);
        if (op == 101) return 32 + (256 - 8) * 8;
        if (op == 20) return 32 + property::capacity;
        return 132;
    }
    static_assert(reply_budget(101) <= sizeof(replies_) && reply_budget(20) <= sizeof(replies_) &&
                  reply_budget(8) <= sizeof(replies_));
    u8* record(u8 type, u32 bytes = 32) {
        u8* p = replies_ + queued_;
        for (u32 i = 0; i < bytes; ++i) p[i] = 0;
        p[0] = type;
        put16(p + 2, sequence_);
        queued_ += bytes;
        return p;
    }
    bool reject(error code, u32 value = 0) {
        auto* p = record(0);
        p[1] = code;
        put32(p + 4, value);
        p[10] = request_[0];
        return true;
    }
    bool setup() {
        // The desktop launcher already authenticated this private channel.
        // Never accept arbitrary protocol versions or pretend to check cookies.
        if (request_[0] != 'l' || get16(request_ + 2) != 11 || get16(request_ + 4) ||
            get16(request_ + 6) || get16(request_ + 8)) return false;
        auto* p = record(1, 132);
        put16(p + 2, 11);
        put16(p + 6, 31);
        put32(p + 8, 1);
        put32(p + 12, id_base);
        put32(p + 16, id_mask);
        put16(p + 24, 3);
        put16(p + 26, sizeof(request_) / 4);
        p[28] = 1; p[29] = 2;
        p[32] = 32; p[33] = 32; p[34] = 8; p[35] = 255;
        p[40] = 'X'; p[41] = 'O'; p[42] = 'S';
        p[44] = 1; p[45] = 1; p[46] = 32;
        p[52] = 24; p[53] = 32; p[54] = 32;
        auto* screen = p + 60;
        put32(screen, root);
        put32(screen + 4, colormap);
        put32(screen + 8, 0xffffff);
        put16(screen + 20, 800); put16(screen + 22, 600);
        put16(screen + 24, 212); put16(screen + 26, 159);
        put16(screen + 28, 1); put16(screen + 30, 1);
        put32(screen + 32, visual);
        screen[38] = 24; screen[39] = 1;
        p[100] = 24; put16(p + 102, 1);
        put32(p + 108, visual);
        p[112] = 4; p[113] = 8; // TrueColor, 8 significant bits per channel
        put16(p + 114, 256);
        put32(p + 116, 0xff0000); put32(p + 120, 0xff00); put32(p + 124, 0xff);
        ready_ = true;
        return true;
    }
    graphics* context(u32 id) {
        for (auto& item : contexts_) if (item.id == id) return &item;
        return nullptr;
    }
    u32 slot(u32 id) const {
        for (u32 i = 0; i < window_limit; ++i)
            if (windows_[i].id == id) return i;
        return window_limit;
    }
    bool ours(u32 id) const { return id && slot(id) < window_limit; }
    bool available(u32 id) {
        return (id & ~id_mask) == id_base && !ours(id) && !context(id);
    }
    u32 sibling(u32 id) const {
        for (const auto& w : windows_) if (w.id && w.id != id) return w.id;
        return 0;
    }
    u8* notify(const window& win, u8 type) {
        if (!(win.events & structure)) return nullptr;
        auto* p = record(type);
        put32(p + 4, win.id);
        put32(p + 8, win.id);
        return p;
    }
    void exposed(const window& win, rect r, u32 remaining = 0) {
        if (!(win.events & expose) || !r.width) return;
        auto* p = record(12);
        put32(p + 4, win.id);
        put16(p + 8, r.x); put16(p + 10, r.y);
        put16(p + 12, r.width); put16(p + 14, r.height);
        put16(p + 16, remaining);
    }
    bool attributes(bool create) {
        const u32 fixed = create ? 32 : 12;
        if (used_ < fixed) return reject(bad_length);
        const u32 id = get32(request_ + 4), mask = get32(request_ + fixed - 4);
        if (used_ != fixed + values_size(mask)) return reject(bad_length);
        if (mask & ~0x281au) return reject(bad_value, mask);
        const u32 index = slot(create ? 0 : id);
        window next{};
        if (create) {
            if (!available(id)) return reject(bad_id, id);
            if (index == window_limit) return reject(bad_alloc);
            if (get32(request_ + 8) != root) return reject(bad_window, get32(request_ + 8));
            const u32 view = get32(request_ + 24);
            if ((request_[1] && request_[1] != 24) || (view && view != visual) ||
                get16(request_ + 22) > 1 || get16(request_ + 20)) return reject(bad_match);
            next = {id, coordinate(request_ + 12), coordinate(request_ + 14),
                    get16(request_ + 16), get16(request_ + 18), 0, 0, false, false};
            if (!next.width || !next.height) return reject(bad_value);
            if (next.width > 800 || next.height > 600) return reject(bad_alloc);
        } else {
            if (!id || index == window_limit) return reject(bad_window, id);
            next = windows_[index];
        }
        const auto* value = request_ + fixed;
        if (mask & 2) { next.background = get32(value); value += 4; }
        if (mask & 8) value += 4; // No border on this visual.
        if (mask & 16) {
            if (*value > 1) return reject(bad_value, *value);
            next.north_west = *value == 1;
            value += 4;
        }
        if (mask & 0x800) {
            next.events = get32(value);
            if (next.events & ~supported_events) return reject(bad_value, next.events);
            value += 4;
        }
        if (mask & 0x2000) {
            const u32 map = get32(value);
            if (map && map != colormap) return reject(bad_color, map);
        }
        windows_[index] = next;
        if (create) top_ = id;
        return true;
    }
    bool configure(surfaces& screens) {
        if (used_ < 12) return reject(bad_length);
        const u32 id = get32(request_ + 4), mask = get16(request_ + 8);
        if (used_ != 12 + values_size(mask)) return reject(bad_length);
        if (mask & ~0x7fu) return reject(bad_value, mask);
        if (id == root) return true;
        const u32 index = slot(id);
        if (!id || index == window_limit) return reject(bad_window, id);
        auto& win = windows_[index];
        auto& out = screens[index];

        // Each value occupies four bytes even for INT16 and CARD16 fields.
        // Reject the entire change before touching native or logical geometry.
        window next = win;
        const auto* value = request_ + 12;
        if (mask & 1) { next.x = coordinate(value); value += 4; }
        if (mask & 2) { next.y = coordinate(value); value += 4; }
        if (mask & 4) { next.width = get16(value); value += 4; }
        if (mask & 8) { next.height = get16(value); value += 4; }
        if (!next.width || !next.height) return reject(bad_value);
        if (next.width > 800 || next.height > 600) return reject(bad_alloc);
        if (mask & 16) {
            if (get16(value)) return reject(bad_match); // Borderless profile.
            value += 4;
        }
        // Native activation controls stacking. A stack-only operation is a
        // no-op for a sole child, but cannot be promised for two siblings.
        if (mask & 32) {
            const u32 other = get32(value);
            if (!(mask & 64) || other == id || other == root) return reject(bad_match);
            if (!ours(other)) return reject(bad_window, other);
            value += 4;
        }
        if ((mask & 64) && *value > 4) return reject(bad_value, *value);
        if ((mask & 64) && sibling(id)) return reject(bad_match);
        const bool resized = next.width != win.width || next.height != win.height;
        if (!resized && next.x == win.x && next.y == win.y) return true;
        rect damage[2]{};
        u32 count = 0;
        if (next.mapped) {
            if (!out.configure(next)) return false;
            if (resized && !next.north_west) {
                damage[count++] = {0, 0, next.width, next.height};
            } else if (resized) {
                const u32 kept = win.height < next.height ? win.height : next.height;
                if (next.width > win.width)
                    damage[count++] = {win.width, 0, next.width - win.width, kept};
                if (next.height > kept)
                    damage[count++] = {0, kept, next.width, next.height - kept};
            }
            for (u32 i = 0; i < count; ++i) out.paint(damage[i], next.background);
            if (count && !out.present()) return false;
        }
        win = next;
        if (auto* event = notify(win, 22)) {
            if (top_ == id) put32(event + 12, sibling(id));
            put16(event + 16, u32(next.x)); put16(event + 18, u32(next.y));
            put16(event + 20, next.width); put16(event + 22, next.height);
        }
        for (u32 i = 0; i < count; ++i) exposed(win, damage[i], count - i - 1);
        return true;
    }
    bool set_gc(bool create) {
        const u32 fixed = create ? 16 : 12;
        if (used_ < fixed) return reject(bad_length);
        const u32 id = get32(request_ + 4), mask = get32(request_ + fixed - 4);
        if (used_ != fixed + values_size(mask)) return reject(bad_length);
        if (mask & ~12u) return reject(bad_value, mask);
        if (create) {
            if (!available(id)) return reject(bad_id, id);
            const u32 drawable = get32(request_ + 8);
            if (!ours(drawable) && drawable != root) return reject(bad_drawable, drawable);
        } else if (!id) return reject(bad_gc, id);
        auto* slot = context(create ? 0 : id);
        if (!slot) return create ? reject(bad_alloc) : reject(bad_gc, id);
        if (create) *slot = {id, 0, 1};
        if (mask & 4) slot->foreground = get32(request_ + fixed);
        if (mask & 8) slot->background = get32(request_ + fixed + (mask & 4 ? 4 : 0));
        return true;
    }
    bool draw(surfaces& screens) {
        if (used_ < 12 || ((used_ - 12) % 8)) return reject(bad_length);
        const u32 id = get32(request_ + 4), gc = get32(request_ + 8);
        const u32 index = slot(id);
        if (!id || index == window_limit) return reject(bad_drawable, id);
        const auto& win = windows_[index];
        auto& out = screens[index];
        auto* brush = context(gc);
        if (!gc || !brush) return reject(bad_gc, gc);
        if (!win.mapped) return true;
        // Validate the complete request before changing pixels. Limit work even
        // for many overlapping rectangles covering the entire screen.
        const auto rectangle = [&](u32 i) {
            const auto* p = request_ + i;
            return win.clip(coordinate(p), coordinate(p + 2), get16(p + 4), get16(p + 6));
        };
        u32 budget = 800 * 600 * 4;
        for (u32 i = 12; i < used_; i += 8) {
            const auto r = rectangle(i);
            if (r.width * r.height > budget) return reject(bad_alloc);
            budget -= r.width * r.height;
        }
        for (u32 i = 12; i < used_; i += 8) {
            const auto r = rectangle(i);
            if (r.width) out.paint(r, brush->foreground);
        }
        return out.present();
    }
    bool put_image(surfaces& screens) {
        constexpr u32 header = 24;
        if (used_ < header) return reject(bad_length);
        const auto* p = request_;
        const u32 id = get32(p + 4), gc = get32(p + 8);
        const u32 index = slot(id);
        if (!id || index == window_limit) return reject(bad_drawable, id);
        const auto& win = windows_[index];
        auto& out = screens[index];
        if (!gc || !context(gc)) return reject(bad_gc, gc);
        if (p[1] > 2) return reject(bad_value, p[1]);
        if (p[1] != 2 || p[20] || p[21] != 24) return reject(bad_match);

        // Validate the entire original image before clipping, including for
        // hidden windows. Request framing already checked four-byte alignment.
        const u32 width = get16(p + 12), height = get16(p + 14);
        if (u64(width) * height != (used_ - header) / 4) return reject(bad_length);
        const i32 x = coordinate(p + 16), y = coordinate(p + 18);
        const auto clipped = win.clip(x, y, width, height);
        if (!win.mapped || !clipped.width) return true;

        // The wire scanline pitch follows the original width. Top and left
        // clipping advances the source without changing the distance between rows.
        const u32 left = u32(i32(clipped.x) - x), top = u32(i32(clipped.y) - y);
        const u32 first = (top * width + left) * 4;
        out.image(clipped, p + header + first, width * 4);
        return out.present();
    }
    bool atom_request() {
        const auto* p = request_;
        if (p[0] == 16) { // InternAtom
            if (used_ < 8 || used_ != 8 + padded(get16(p + 4))) return reject(bad_length);
            if (p[1] > 1) return reject(bad_value, p[1]);
            const u32 atom = atoms_.intern(p + 8, get16(p + 4), p[1] != 0);
            if (!atom && !p[1]) return reject(bad_alloc);
            put32(record(1) + 8, atom);
            return true;
        }
        if (used_ != 8) return reject(bad_length); // GetAtomName
        const u32 atom = get32(p + 4);
        if (!atoms_.valid(atom)) return reject(bad_atom, atom);
        u32 length;
        const auto* name = atoms_.name(atom, length);
        auto* reply = record(1, 32 + padded(length));
        put32(reply + 4, padded(length) / 4);
        put16(reply + 8, length);
        for (u32 i = 0; i < length; ++i) reply[32 + i] = name[i];
        return true;
    }
    bool properties_request() {
        const auto* p = request_;
        const u32 fixed = p[0] == 21 ? 8 : p[0] == 19 ? 12 : 24;
        if (used_ < fixed || (p[0] != 18 && used_ != fixed)) return reject(bad_length);
        const u32 owner = get32(p + 4);
        if (owner != root && !ours(owner)) return reject(bad_window, owner);
        if (p[0] == 21) { // ListProperties
            u32 count = 0;
            for (const auto& entry : properties_.entries)
                if (entry.owner == owner) ++count;
            auto* reply = record(1, 32 + count * 4);
            put32(reply + 4, count);
            put16(reply + 8, count);
            auto* cursor = reply + 32;
            for (const auto& entry : properties_.entries) {
                if (entry.owner != owner) continue;
                put32(cursor, entry.atom);
                cursor += 4;
            }
            return true;
        }
        const u32 atom = get32(p + 8);
        if (!atoms_.valid(atom)) return reject(bad_atom, atom);
        auto* slot = properties_.find(owner, atom);
        if (p[0] == 19) { // DeleteProperty
            if (slot) slot->owner = 0;
            return true;
        }
        const u32 type = get32(p + 12);
        if ((type || p[0] == 18) && !atoms_.valid(type)) return reject(bad_atom, type);
        if (p[0] == 18) { // ChangeProperty
            const u32 format = p[16];
            if (p[1] > 2) return reject(bad_value, p[1]);
            if (format != 8 && format != 16 && format != 32) return reject(bad_value, format);
            const u64 bytes = u64(get32(p + 20)) * (format / 8);
            if (bytes > used_ - 24 || padded(u32(bytes)) != used_ - 24) return reject(bad_length);
            if (slot && p[1] && (type != slot->type || format != slot->format))
                return reject(bad_match);
            const u32 kept = slot && p[1] ? slot->size : 0;
            if (bytes > property::capacity - kept) return reject(bad_alloc);
            if (!slot) {
                slot = properties_.vacant();
                if (!slot) return reject(bad_alloc);
                slot->owner = owner;
                slot->atom = atom;
                slot->size = 0;
            }
            slot->type = type;
            slot->format = format;
            slot->store(p[1], p + 24, u32(bytes));
            return true;
        }
        // GetProperty offsets and lengths are measured in four-byte units.
        // The returned count is in elements and bytes_after is always bytes.
        if (p[1] > 1) return reject(bad_value, p[1]);
        if (!slot) { record(1); return true; }
        const bool match = !type || type == slot->type;
        const u32 offset = get32(p + 16);
        if (match && offset > slot->size / 4) return reject(bad_value, offset);
        const u32 start = match ? offset * 4 : 0;
        const u32 available = slot->size - start;
        const u64 limit = match ? u64(get32(p + 20)) * 4 : 0;
        const u32 count = limit < available ? u32(limit) : available;
        auto* reply = record(1, 32 + padded(count));
        reply[1] = u8(slot->format);
        put32(reply + 4, padded(count) / 4);
        put32(reply + 8, slot->type);
        put32(reply + 12, available - count);
        put32(reply + 16, count / (slot->format / 8));
        for (u32 i = 0; i < count; ++i) reply[32 + i] = slot->data[start + i];
        if (p[1] && match && count == available) slot->owner = 0;
        return true;
    }
    bool send_client_message() {
        // SendEvent is private to this connection. Only ClientMessage is
        // supported, never synthetic hardware input or server replies.
        const auto* p = request_;
        if (used_ != 44) return reject(bad_length);
        if (p[1] > 1) return reject(bad_value, p[1]);
        const u32 destination = get32(p + 4), mask = get32(p + 8);
        if (destination != root && !ours(destination)) return reject(bad_window, destination);
        if (mask & ~0x1ffffffu) return reject(bad_value, mask);
        const auto* event = p + 12;
        if ((event[0] & 0x7f) != 33) return reject(bad_value, event[0]);
        if (event[1] != 8 && event[1] != 16 && event[1] != 32) return reject(bad_value, event[1]);
        // The server owns the root and has no subscriber there. The only
        // possible ancestor of either top-level window is this same root.
        if (destination == root || (mask && !(mask & windows_[slot(destination)].events))) return true;
        auto* out = record(0x80 | 33);
        out[1] = event[1];
        // The embedded window and message type are client data. Route by
        // destination only, and keep the sequence assigned by record().
        for (u32 i = 4; i < 32; ++i) out[i] = event[i];
        return true;
    }
    void close_request(u32 id, u32 time) {
        // Lookup only. An unregistered client retains its own close policy.
        constexpr char protocols[] = "WM_PROTOCOLS", remove[] = "WM_DELETE_WINDOW";
        const u32 type = atoms_.intern(reinterpret_cast<const u8*>(protocols), sizeof(protocols) - 1, true);
        const u32 action = atoms_.intern(reinterpret_cast<const u8*>(remove), sizeof(remove) - 1, true);
        if (!type || !action) return;
        const auto* list = properties_.find(id, type);
        if (!list || list->type != 4 || list->format != 32) return; // ATOM/32
        for (u32 i = 0; i < list->size; i += 4) {
            if (get32(list->data + i) != action) continue;
            auto* event = record(0x80 | 33);
            event[1] = 32;
            put32(event + 4, id);
            put32(event + 8, type);
            put32(event + 12, action);
            put32(event + 16, time);
            return;
        }
    }
    bool dispatch(surfaces& screens) {
        const auto* p = request_;
        const u32 id = used_ >= 8 ? get32(p + 4) : 0;
        switch (p[0]) {
        case 1: case 2: return attributes(p[0] == 1);
        case 4: case 8: case 10: { // DestroyWindow, MapWindow, UnmapWindow
            if (used_ != 8) return reject(bad_length);
            const u32 index = slot(id);
            if (!id || index == window_limit) return reject(bad_window, id);
            auto& win = windows_[index];
            auto& out = screens[index];
            if (p[0] == 8) {
                if (win.mapped) return true;
                if (!out.create(win)) return reject(bad_alloc);
                win.mapped = true;
                const rect all{0, 0, win.width, win.height};
                out.paint(all, win.background);
                if (!out.present()) return false;
                notify(win, 19);
                exposed(win, all);
                if (!sample(screens)) return false;
                // A newly mapped native window is placed behind an existing
                // sibling if some other application holds activation.
                if (const auto other = sibling(id); other && windows_[slot(other)].mapped)
                    top_ = focus_ ? focus_ : other;
            } else {
                if (win.mapped) {
                    if (!out.destroy()) return false;
                    win.mapped = false;
                    win.buttons = 0;
                    notify(win, 18);
                    if (!sample(screens)) return false;
                }
                if (p[0] == 4) {
                    notify(win, 17);
                    properties_.clear(id);
                    if (top_ == id) top_ = sibling(id);
                    win = {};
                }
            }
            return true;
        }
        case 12: return configure(screens);
        case 14: { // GetGeometry
            if (used_ != 8) return reject(bad_length);
            if (!ours(id) && id != root) return reject(bad_drawable, id);
            auto* reply = record(1);
            reply[1] = 24;
            put32(reply + 8, root);
            if (id == root) {
                put16(reply + 16, 800);
                put16(reply + 18, 600);
            } else {
                const auto& win = windows_[slot(id)];
                put16(reply + 12, u32(win.x));
                put16(reply + 14, u32(win.y));
                put16(reply + 16, win.width);
                put16(reply + 18, win.height);
            }
            return true;
        }
        case 15: { // QueryTree returns the private children from bottom to top.
            if (used_ != 8) return reject(bad_length);
            if (id != root && !ours(id)) return reject(bad_window, id);
            const u32 lower = sibling(top_);
            const u32 count = id != root || !top_ ? 0 : lower ? 2 : 1;
            auto* reply = record(1, 32 + 4 * count);
            put32(reply + 4, count);
            put32(reply + 8, root);
            put32(reply + 12, id == root ? 0 : root);
            put16(reply + 16, count);
            if (count == 2) put32(reply + 32, lower);
            if (count) put32(reply + 32 + 4 * (count - 1), top_);
            return true;
        }
        case 16: case 17: return atom_request();
        case 18: case 19: case 20: case 21: return properties_request();
        case 25: return send_client_message();
        case 43: { // GetInputFocus is also XCB's checked-request fence.
            if (used_ != 4) return reject(bad_length);
            if (!sample(screens)) return false;
            auto* reply = record(1);
            put32(reply + 8, focus_ ? focus_ : root);
            return true;
        }
        case 55: case 56: return set_gc(p[0] == 55);
        case 60: {
            if (used_ != 8) return reject(bad_length);
            auto* gc = context(id);
            if (!id || !gc) return reject(bad_gc, id);
            *gc = {};
            return true;
        }
        case 61: { // ClearArea
            if (used_ != 16) return reject(bad_length);
            const u32 index = slot(id);
            if (!id || index == window_limit) return reject(bad_window, id);
            auto& out = screens[index];
            const auto& win = windows_[index];
            if (p[1] > 1) return reject(bad_value, p[1]);
            const i32 x = coordinate(p + 8), y = coordinate(p + 10);
            const u32 w = get16(p + 12), h = get16(p + 14);
            const auto r = win.clip(x, y, w ? w : 65535, h ? h : 65535);
            if (win.mapped && r.width) {
                out.paint(r, win.background);
                if (!out.present()) return false;
                if (p[1]) exposed(win, r);
            }
            return true;
        }
        case 70: return draw(screens);
        case 72: return put_image(screens);
        case 98: // QueryExtension: this core server advertises no extensions.
            if (used_ < 8 || used_ != 8 + padded(get16(p + 4))) return reject(bad_length);
            record(1);
            return true;
        case 101: { // GetKeyboardMapping
            if (used_ != 8) return reject(bad_length);
            const u32 first = p[4], count = p[5];
            if (first < 8) return reject(bad_value, first);
            if (first + count > 256) return reject(bad_value, count);
            auto* reply = record(1, 32 + count * 8);
            reply[1] = 2;
            put32(reply + 4, count * 2);
            for (u32 i = 0; i < count; ++i) {
                const auto pair = keysyms(first + i);
                put32(reply + 32 + i * 8, pair.plain);
                put32(reply + 36 + i * 8, pair.shifted);
            }
            return true;
        }
        case 119: { // GetModifierMapping
            if (used_ != 4) return reject(bad_length);
            auto* reply = record(1, 48);
            reply[1] = 2;
            put32(reply + 4, 4);
            constexpr u8 keys[] = {50, 62, 66, 0, 37, 105, 64, 108};
            for (u32 i = 0; i < sizeof(keys); ++i) reply[32 + i] = keys[i];
            return true;
        }
        case 127: return true;
        default: return reject(bad_request);
        }
    }

    void input(window& win, const interactium::input_payload& e, u32 time) {
        using interactium::input_kind;
        if (e.kind == input_kind::close) {
            close_request(win.id, time);
            return;
        }
        const auto previous = modifiers_;
        modifiers_ = (e.modifiers & 1) | ((e.modifiers & 8) >> 2) | ((e.modifiers & 6) << 1);
        u32 state = modifiers_;
        const auto event = [&](u8 type, u8 detail) {
            const u32 motion = pointer_motion | (win.buttons ? button_motion : 0) | (win.buttons << 8);
            const u32 mask = type == 6 ? motion : 1u << (type - 2);
            if (!(win.events & mask)) return;
            auto* p = record(type);
            p[1] = detail;
            put32(p + 4, time); put32(p + 8, root); put32(p + 12, win.id);
            put16(p + 20, u32(e.x)); put16(p + 22, u32(e.y));
            put16(p + 24, u32(e.x) - u32(win.x)); put16(p + 26, u32(e.y) - u32(win.y));
            put16(p + 28, state | (win.buttons << 8));
            p[30] = 1;
        };
        if (e.kind == input_kind::key_press || e.kind == input_kind::key_release) {
            // Interactium reports modifiers after a transition. X11 reports
            // their previous state, including the first of two Shift releases.
            const u32 changed = modifier_bit(e.code);
            state = (modifiers_ & ~changed) | (previous & changed);
            if (const u8 code = keycode(e.code))
                event(e.kind == input_kind::key_press ? 2 : 3, code);
            return;
        }
        const u32 next = (e.buttons & 1) | ((e.buttons & 2) << 1) | ((e.buttons & 4) >> 1);
        if (e.kind == input_kind::resync) { win.buttons = next; return; }
        for (u8 i = 0; i < 3; ++i) {
            const u32 bit = 1u << i;
            if ((win.buttons ^ next) & bit) {
                event((next & bit) ? 4 : 5, u8(i + 1));
                win.buttons ^= bit;
            }
        }
        if (e.dx || e.dy || e.kind == input_kind::pointer_motion) event(6, 0);
    }
    void change_focus(u32 next) {
        if (focus_ == next) return;
        const auto event = [&](u32 id, u8 type) {
            if (!ours(id) || !(windows_[slot(id)].events & focus_change)) return;
            auto* p = record(type);
            p[1] = focus_ && next ? 3 : 0; // Nonlinear between siblings, Ancestor at root.
            put32(p + 4, id);
        };
        event(focus_, 10);
        event(next, 9);
        focus_ = next;
        if (next && windows_[0].mapped && windows_[1].mapped) top_ = next;
    }
    bool sample(surfaces& screens) {
        // The service keeps a FIFO per native object. Consume at most one
        // sample from each in a round, retaining the original target even
        // for a captured release delivered after a focus change.
        struct pending {
            interactium::input_payload event;
            u32 time, index;
        };
        pending samples[window_limit]{};
        u32 next = 0, count = 0, mapped = 0;
        // Sample the previous focus first. If activation moves between
        // the two reads, prefer the other window's newer observation.
        const u32 first = focus_ && focus_ == windows_[1].id ? 1 : 0;
        for (u32 n = 0; n < window_limit; ++n) {
            const u32 i = first ^ n;
            if (!windows_[i].mapped) continue;
            ++mapped;
            auto& item = samples[count];
            bool focused = false;
            const i64 status = screens[i].poll(item.event, item.time, focused);
            if (status == 0) {
                item.index = i;
                ++count;
            } else if (status != -11) return false;
            if (focused) next = windows_[i].id;
        }
        if (!mapped) modifiers_ = 0;
        change_focus(next);
        const bool reverse = count == 2 && samples[1].event.input_sequence < samples[0].event.input_sequence;
        for (u32 i = 0; i < count; ++i) {
            const auto& item = samples[reverse ? 1 - i : i];
            input(windows_[item.index], item.event, item.time);
        }
        return true;
    }

public:
    void reset() {
        for (auto& win : windows_) win = {};
        for (auto& gc : contexts_) gc = {};
        atoms_.reset();
        properties_.clear();
        used_ = queued_ = sequence_ = focus_ = top_ = modifiers_ = 0;
        wanted_ = 12;
        ready_ = closed_ = false;
    }
    i64 send(surfaces& screens, const u8* data, u32 bytes) {
        if (closed_) return 0;
        u32 done = 0;
        while (done < bytes) {
            const u32 budget = ready_ ? reply_budget(used_ ? request_[0] : data[done]) : 132;
            if (sizeof(replies_) - queued_ < budget) break;
            const u32 n = wanted_ - used_ < bytes - done ? wanted_ - used_ : bytes - done;
            for (u32 i = 0; i < n; ++i) request_[used_++] = data[done++];
            if (used_ != wanted_) break;
            if (ready_ && wanted_ == 4) {
                wanted_ = 4 * get16(request_ + 2);
                if (!wanted_ || wanted_ > sizeof(request_)) { closed_ = true; break; }
                if (wanted_ > 4) continue;
            }
            if (ready_) ++sequence_;
            if (!(ready_ ? dispatch(screens) : setup())) { closed_ = true; break; }
            used_ = 0; wanted_ = 4;
        }
        return done ? i64(done) : -11;
    }
    i64 receive(surfaces& screens, u8* data, u32 capacity) {
        if (!queued_ && !closed_ && !sample(screens)) closed_ = true;
        if (!queued_) return closed_ ? 0 : -11;
        const u32 n = capacity < queued_ ? capacity : queued_;
        for (u32 i = 0; i < n; ++i) data[i] = replies_[i];
        queued_ -= n;
        for (u32 i = 0; i < queued_; ++i) replies_[i] = replies_[i + n];
        return n;
    }
};
} // namespace xos::mwh::x11
