// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#pragma once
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

struct window {
    u32 id;
    i32 x, y;
    u32 width, height, background, events;
    bool mapped;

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

template<class Backend>
class connection {
    static constexpr u32 root = 0x100, colormap = 0x101, visual = 0x102;
    static constexpr u32 id_base = 0x200000, id_mask = 0x1fffff;
    static constexpr u32 expose = 1u << 15, structure = 1u << 17;
    static constexpr u32 pointer_motion = 1u << 6, button_motion = 1u << 13;
    static constexpr u32 supported_events = 15u | pointer_motion | button_motion |
                                            (7u << 8) | expose | structure;
    enum error : u8 {
        bad_request = 1, bad_value = 2, bad_window = 3, bad_match = 8, bad_drawable = 9,
        bad_alloc = 11, bad_gc = 13, bad_id = 14, bad_length = 16
    };
    struct graphics { u32 id, foreground; };
    window win_{};
    graphics contexts_[16]{};
    u8 request_[16384]{}, replies_[2048]{};
    u32 used_ = 0, wanted_ = 12, queued_ = 0, sequence_ = 0, buttons_ = 0, modifiers_ = 0;
    bool ready_ = false, closed_ = false;

    // A setup reply uses 132 bytes. A request or one input sample can emit at
    // most four 32-byte records. Callers reserve that space before dispatch.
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
    bool available(u32 id) {
        return (id & ~id_mask) == id_base && id != win_.id && !context(id);
    }
    bool ours(u32 id) const { return id && id == win_.id; }
    u8* notify(u8 type) {
        if (!(win_.events & structure)) return nullptr;
        auto* p = record(type);
        put32(p + 4, win_.id);
        put32(p + 8, win_.id);
        return p;
    }
    void exposed(rect r) {
        if (!(win_.events & expose) || !r.width) return;
        auto* p = record(12);
        put32(p + 4, win_.id);
        put16(p + 8, r.x); put16(p + 10, r.y);
        put16(p + 12, r.width); put16(p + 14, r.height);
    }
    bool attributes(bool create) {
        const u32 fixed = create ? 32 : 12;
        if (used_ < fixed) return reject(bad_length);
        const u32 id = get32(request_ + 4), mask = get32(request_ + fixed - 4);
        if (used_ != fixed + values_size(mask)) return reject(bad_length);
        if (mask & ~0x80au) return reject(bad_value, mask);
        window next = win_;
        if (create) {
            if (!available(id)) return reject(bad_id, id);
            if (win_.id) return reject(bad_alloc);
            if (get32(request_ + 8) != root) return reject(bad_window, get32(request_ + 8));
            const u32 view = get32(request_ + 24);
            if ((request_[1] && request_[1] != 24) || (view && view != visual) ||
                get16(request_ + 22) > 1 || get16(request_ + 20)) return reject(bad_match);
            next = {id, coordinate(request_ + 12), coordinate(request_ + 14),
                    get16(request_ + 16), get16(request_ + 18), 0, 0, false};
            if (!next.width || !next.height) return reject(bad_value);
            if (next.width > 800 || next.height > 600) return reject(bad_alloc);
        } else if (!ours(id)) return reject(bad_window, id);
        const auto* value = request_ + fixed;
        if (mask & 2) { next.background = get32(value); value += 4; }
        if (mask & 8) value += 4; // No border on this visual.
        if (mask & 0x800) {
            next.events = get32(value);
            if (next.events & ~supported_events) return reject(bad_value, next.events);
        }
        win_ = next;
        return true;
    }
    bool configure(Backend& out) {
        if (used_ < 12) return reject(bad_length);
        const u32 id = get32(request_ + 4), mask = get16(request_ + 8);
        if (used_ != 12 + values_size(mask)) return reject(bad_length);
        if (mask & ~0x7fu) return reject(bad_value, mask);
        if (id == root) return true;
        if (!ours(id)) return reject(bad_window, id);

        // Each value occupies four bytes even for INT16 and CARD16 fields.
        // Reject the entire change before touching native or logical geometry.
        window next = win_;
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
        // Our private root has a single child. No other XID can be a
        // sibling and restacking alone cannot affect the native desktop.
        if (mask & 32) {
            const u32 sibling = get32(value);
            if (!(mask & 64) || sibling == id || sibling == root) return reject(bad_match);
            return reject(bad_window, sibling);
        }
        if ((mask & 64) && *value > 4) return reject(bad_value, *value);
        const bool resized = next.width != win_.width || next.height != win_.height;
        if (!resized && next.x == win_.x && next.y == win_.y) return true;
        const rect all{0, 0, next.width, next.height};
        if (next.mapped) {
            if (!out.configure(next)) return false;
            // The default X11 bit-gravity is Forget. Interactium preserves
            // intersections, so replace the entire surface on a size change.
            if (resized) {
                out.paint(all, next.background);
                if (!out.present()) return false;
            }
        }
        win_ = next;
        if (auto* event = notify(22)) {
            put16(event + 16, u32(next.x)); put16(event + 18, u32(next.y));
            put16(event + 20, next.width); put16(event + 22, next.height);
        }
        if (next.mapped && resized) exposed(all);
        return true;
    }
    bool set_gc(bool create) {
        const u32 fixed = create ? 16 : 12;
        if (used_ < fixed) return reject(bad_length);
        const u32 id = get32(request_ + 4), mask = get32(request_ + fixed - 4);
        if (used_ != fixed + values_size(mask)) return reject(bad_length);
        if (mask & ~4u) return reject(bad_value, mask);
        if (create) {
            if (!available(id)) return reject(bad_id, id);
            const u32 drawable = get32(request_ + 8);
            if (!ours(drawable) && drawable != root) return reject(bad_drawable, drawable);
        } else if (!id) return reject(bad_gc, id);
        auto* slot = context(create ? 0 : id);
        if (!slot) return create ? reject(bad_alloc) : reject(bad_gc, id);
        if (create) *slot = {id, 0};
        if (mask & 4) slot->foreground = get32(request_ + fixed);
        return true;
    }
    bool draw(Backend& out) {
        if (used_ < 12 || ((used_ - 12) % 8)) return reject(bad_length);
        const u32 id = get32(request_ + 4), gc = get32(request_ + 8);
        if (!ours(id)) return reject(bad_drawable, id);
        auto* brush = context(gc);
        if (!gc || !brush) return reject(bad_gc, gc);
        if (!win_.mapped) return true;
        // Validate the complete request before changing pixels. Limit work even
        // for many overlapping rectangles covering the entire screen.
        const auto rectangle = [&](u32 i) {
            const auto* p = request_ + i;
            return win_.clip(coordinate(p), coordinate(p + 2), get16(p + 4), get16(p + 6));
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
    bool put_image(Backend& out) {
        constexpr u32 header = 24;
        if (used_ < header) return reject(bad_length);
        const auto* p = request_;
        const u32 id = get32(p + 4), gc = get32(p + 8);
        if (!ours(id)) return reject(bad_drawable, id);
        if (!gc || !context(gc)) return reject(bad_gc, gc);
        if (p[1] > 2) return reject(bad_value, p[1]);
        if (p[1] != 2 || p[20] || p[21] != 24) return reject(bad_match);

        // Validate the entire original image before clipping, including for
        // hidden windows. Request framing already checked four-byte alignment.
        const u32 width = get16(p + 12), height = get16(p + 14);
        if (u64(width) * height != (used_ - header) / 4) return reject(bad_length);
        const i32 x = coordinate(p + 16), y = coordinate(p + 18);
        const auto clipped = win_.clip(x, y, width, height);
        if (!win_.mapped || !clipped.width) return true;

        // The wire scanline pitch follows the original width. Top and left
        // clipping advances the source without changing the distance between rows.
        const u32 left = u32(i32(clipped.x) - x), top = u32(i32(clipped.y) - y);
        const u32 first = (top * width + left) * 4;
        out.image(clipped, p + header + first, width * 4);
        return out.present();
    }
    bool dispatch(Backend& out) {
        const auto* p = request_;
        const u32 id = used_ >= 8 ? get32(p + 4) : 0;
        switch (p[0]) {
        case 1: case 2: return attributes(p[0] == 1);
        case 4: case 8: case 10: { // DestroyWindow, MapWindow, UnmapWindow
            if (used_ != 8) return reject(bad_length);
            if (!ours(id)) return reject(bad_window, id);
            if (p[0] == 8) {
                if (win_.mapped) return true;
                if (!out.create(win_)) return reject(bad_alloc);
                win_.mapped = true;
                const rect all{0, 0, win_.width, win_.height};
                out.paint(all, win_.background);
                if (!out.present()) return false;
                notify(19);
                exposed(all);
            } else {
                if (win_.mapped) {
                    if (!out.destroy()) return false;
                    win_.mapped = false;
                    buttons_ = modifiers_ = 0;
                    notify(18);
                }
                if (p[0] == 4) { notify(17); win_ = {}; }
            }
            return true;
        }
        case 12: return configure(out);
        case 14: { // GetGeometry
            if (used_ != 8) return reject(bad_length);
            if (!ours(id) && id != root) return reject(bad_drawable, id);
            auto* reply = record(1);
            reply[1] = 24;
            put32(reply + 8, root);
            put16(reply + 12, id == root ? 0 : u32(win_.x));
            put16(reply + 14, id == root ? 0 : u32(win_.y));
            put16(reply + 16, id == root ? 800 : win_.width);
            put16(reply + 18, id == root ? 600 : win_.height);
            return true;
        }
        case 43: { // GetInputFocus is also XCB's checked-request fence.
            if (used_ != 4) return reject(bad_length);
            auto* reply = record(1);
            put32(reply + 8, win_.mapped ? win_.id : root);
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
            if (!ours(id)) return reject(bad_window, id);
            if (p[1] > 1) return reject(bad_value, p[1]);
            const i32 x = coordinate(p + 8), y = coordinate(p + 10);
            const u32 w = get16(p + 12), h = get16(p + 14);
            const auto r = win_.clip(x, y, w ? w : 65535, h ? h : 65535);
            if (win_.mapped && r.width) {
                out.paint(r, win_.background);
                if (!out.present()) return false;
                if (p[1]) exposed(r);
            }
            return true;
        }
        case 70: return draw(out);
        case 72: return put_image(out);
        case 98: // QueryExtension: this core server advertises no extensions.
            if (used_ < 8 || used_ != 8 + padded(get16(p + 4))) return reject(bad_length);
            record(1);
            return true;
        case 127: return true;
        default: return reject(bad_request);
        }
    }

    void input(const interactium::input_payload& e, u32 time) {
        using interactium::input_kind;
        const auto previous = modifiers_;
        modifiers_ = (e.modifiers & 1) | ((e.modifiers & 8) >> 2) | ((e.modifiers & 6) << 1);
        u32 state = modifiers_;
        const auto event = [&](u8 type, u8 detail) {
            const u32 motion = pointer_motion | (buttons_ ? button_motion : 0) | (buttons_ << 8);
            const u32 mask = type == 6 ? motion : 1u << (type - 2);
            if (!(win_.events & mask)) return;
            auto* p = record(type);
            p[1] = detail;
            put32(p + 4, time); put32(p + 8, root); put32(p + 12, win_.id);
            put16(p + 20, u32(e.x)); put16(p + 22, u32(e.y));
            put16(p + 24, u32(e.x) - u32(win_.x)); put16(p + 26, u32(e.y) - u32(win_.y));
            put16(p + 28, state | (buttons_ << 8));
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
        if (e.kind == input_kind::resync) { buttons_ = next; return; }
        for (u8 i = 0; i < 3; ++i) {
            const u32 bit = 1u << i;
            if ((buttons_ ^ next) & bit) {
                event((next & bit) ? 4 : 5, u8(i + 1));
                buttons_ ^= bit;
            }
        }
        if (e.dx || e.dy || e.kind == input_kind::pointer_motion) event(6, 0);
    }

public:
    void reset() {
        win_ = {};
        for (auto& gc : contexts_) gc = {};
        used_ = queued_ = sequence_ = buttons_ = modifiers_ = 0;
        wanted_ = 12;
        ready_ = closed_ = false;
    }
    i64 send(Backend& out, const u8* data, u32 bytes) {
        if (closed_) return 0;
        u32 done = 0;
        while (done < bytes && sizeof(replies_) - queued_ >= 132) {
            const u32 n = wanted_ - used_ < bytes - done ? wanted_ - used_ : bytes - done;
            for (u32 i = 0; i < n; ++i) request_[used_++] = data[done++];
            if (used_ != wanted_) break;
            if (ready_ && wanted_ == 4) {
                wanted_ = 4 * get16(request_ + 2);
                if (!wanted_ || wanted_ > sizeof(request_)) { closed_ = true; break; }
                if (wanted_ > 4) continue;
            }
            if (ready_) ++sequence_;
            if (!(ready_ ? dispatch(out) : setup())) { closed_ = true; break; }
            used_ = 0; wanted_ = 4;
        }
        return done ? i64(done) : -11;
    }
    i64 receive(Backend& out, u8* data, u32 capacity) {
        if (!queued_ && !closed_ && win_.mapped) {
            interactium::input_payload e{};
            u32 time = 0;
            const i64 status = out.poll(e, time);
            if (status == 0) input(e, time);
            else if (status != -11) closed_ = true;
        }
        if (!queued_) return closed_ ? 0 : -11;
        const u32 n = capacity < queued_ ? capacity : queued_;
        for (u32 i = 0; i < n; ++i) data[i] = replies_[i];
        queued_ -= n;
        for (u32 i = 0; i < queued_; ++i) replies_[i] = replies_[i + n];
        return n;
    }
};
} // namespace xos::mwh::x11
