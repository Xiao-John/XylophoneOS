// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#pragma once
#include <xos/interactium_abi.hpp>

namespace xos::mwh::x11 {
// Core X11 atoms have fixed numbers independent of the client. Names created
// via InternAtom are counted byte strings scoped to this private display.
class atom_table {
    static constexpr char core[][24] = {
        "", "PRIMARY", "SECONDARY", "ARC", "ATOM", "BITMAP", "CARDINAL", "COLORMAP", "CURSOR",
        "CUT_BUFFER0", "CUT_BUFFER1", "CUT_BUFFER2", "CUT_BUFFER3", "CUT_BUFFER4", "CUT_BUFFER5",
        "CUT_BUFFER6", "CUT_BUFFER7", "DRAWABLE", "FONT", "INTEGER", "PIXMAP", "POINT", "RECTANGLE",
        "RESOURCE_MANAGER", "RGB_COLOR_MAP", "RGB_BEST_MAP", "RGB_BLUE_MAP", "RGB_DEFAULT_MAP",
        "RGB_GRAY_MAP", "RGB_GREEN_MAP", "RGB_RED_MAP", "STRING", "VISUALID", "WINDOW",
        "WM_COMMAND", "WM_HINTS", "WM_CLIENT_MACHINE", "WM_ICON_NAME", "WM_ICON_SIZE", "WM_NAME",
        "WM_NORMAL_HINTS", "WM_SIZE_HINTS", "WM_ZOOM_HINTS", "MIN_SPACE", "NORM_SPACE", "MAX_SPACE",
        "END_SPACE", "SUPERSCRIPT_X", "SUPERSCRIPT_Y", "SUBSCRIPT_X", "SUBSCRIPT_Y",
        "UNDERLINE_POSITION", "UNDERLINE_THICKNESS", "STRIKEOUT_ASCENT", "STRIKEOUT_DESCENT",
        "ITALIC_ANGLE", "X_HEIGHT", "QUAD_WIDTH", "WEIGHT", "POINT_SIZE", "RESOLUTION", "COPYRIGHT",
        "NOTICE", "FONT_NAME", "FAMILY_NAME", "FULL_NAME", "CAP_HEIGHT", "WM_CLASS", "WM_TRANSIENT_FOR"
    };
    static constexpr u32 first = sizeof(core) / sizeof(core[0]);
    struct name_entry { u8 bytes[64]; u32 length; };
    name_entry names_[32]{};
    u32 count_ = 0;
public:
    void reset() { count_ = 0; }
    bool valid(u32 atom) const { return atom && atom < first + count_; }
    const u8* name(u32 atom, u32& length) const {
        if (atom < first) {
            length = 0;
            while (core[atom][length]) ++length;
            return reinterpret_cast<const u8*>(core[atom]);
        }
        const auto& entry = names_[atom - first];
        length = entry.length;
        return entry.bytes;
    }
    u32 intern(const u8* bytes, u32 length, bool only_if_exists) {
        if (length > sizeof(names_[0].bytes)) return 0;
        for (u32 i = 1; i < first + count_; ++i) {
            u32 size;
            const auto* candidate = name(i, size);
            if (size != length) continue;
            u32 j = 0;
            while (j < size && candidate[j] == bytes[j]) ++j;
            if (j == size) return i;
        }
        if (only_if_exists || count_ == sizeof(names_) / sizeof(names_[0])) return 0;
        auto& entry = names_[count_];
        entry.length = length;
        for (u32 i = 0; i < length; ++i) entry.bytes[i] = bytes[i];
        return first + count_++;
    }
};

struct property {
    static constexpr u32 capacity = 1024;
    u32 owner, atom, type, format, size;
    u8 data[capacity];

    void store(u8 mode, const u8* source, u32 bytes) {
        if (mode == 0) size = 0; // Replace
        if (mode == 1) { // Prepend
            for (u32 i = size; i; --i) data[bytes + i - 1] = data[i - 1];
        }
        const u32 offset = mode == 2 ? size : 0;
        for (u32 i = 0; i < bytes; ++i) data[offset + i] = source[i];
        size += bytes;
    }
};

struct property_table {
    property entries[16]{};
    property* find(u32 owner, u32 atom) {
        for (auto& entry : entries)
            if (entry.owner == owner && entry.atom == atom) return &entry;
        return nullptr;
    }
    property* vacant() {
        for (auto& entry : entries)
            if (!entry.owner) return &entry;
        return nullptr;
    }
    void clear(u32 owner = 0) {
        for (auto& entry : entries)
            if (!owner || entry.owner == owner) entry.owner = 0;
    }
};
} // namespace xos::mwh::x11
