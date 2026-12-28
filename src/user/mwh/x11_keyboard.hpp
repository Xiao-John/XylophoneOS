// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#pragma once
#include <xos/interactium_abi.hpp>

namespace xos::mwh::x11 {
// Two columns for core XLookupString. Keycodes match the evdev numbering
// emitted by the bridge. Unsupported keys have NoSymbol in both columns.
struct key_pair { u32 plain, shifted; };

inline key_pair keysyms(u32 code) {
    if (code >= 10 && code <= 21) {
        constexpr u8 plain[] = "1234567890-=";
        constexpr u8 shifted[] = "!@#$%^&*()_+";
        return {plain[code - 10], shifted[code - 10]};
    }
    if (code >= 24 && code <= 35) {
        constexpr u8 plain[] = "qwertyuiop[]", shifted[] = "QWERTYUIOP{}";
        return {plain[code - 24], shifted[code - 24]};
    }
    if (code >= 38 && code <= 49) {
        constexpr u8 plain[] = "asdfghjkl;'`", shifted[] = "ASDFGHJKL:\"~";
        return {plain[code - 38], shifted[code - 38]};
    }
    if (code >= 51 && code <= 61) {
        constexpr u8 plain[] = "\\zxcvbnm,./", shifted[] = "|ZXCVBNM<>?";
        return {plain[code - 51], shifted[code - 51]};
    }
    if (code >= 67 && code <= 76) return {0xffbe + code - 67, 0}; // F1..F10
    if (code >= 79 && code <= 91) {
        constexpr u32 keypad[] = {0xff95, 0xff97, 0xff9a, 0xffad, 0xff96, 0xff9d, 0xff98,
                                  0xffab, 0xff9c, 0xff99, 0xff9b, 0xff9e, 0xff9f};
        constexpr u32 numeric[] = {0xffb7, 0xffb8, 0xffb9, 0, 0xffb4, 0xffb5, 0xffb6,
                                   0, 0xffb1, 0xffb2, 0xffb3, 0xffb0, 0xffae};
        return {keypad[code - 79], numeric[code - 79]};
    }
    if (code >= 110 && code <= 119) {
        constexpr u32 navigation[] = {0xff50, 0xff52, 0xff55, 0xff51, 0xff53,
                                      0xff57, 0xff54, 0xff56, 0xff63, 0xffff};
        return {navigation[code - 110], 0};
    }
    switch (code) {
    case 9: return {0xff1b, 0}; // Escape
    case 22: return {0xff08, 0};
    case 23: return {0xff09, 0xfe20};
    case 36: return {0xff0d, 0};
    case 37: return {0xffe3, 0}; // Control_L
    case 50: return {0xffe1, 0}; // Shift_L
    case 62: return {0xffe2, 0};
    case 63: return {0xffaa, 0};
    case 64: return {0xffe9, 0}; // Alt_L
    case 65: return {' ', 0};
    case 66: return {0xffe5, 0};
    case 77: return {0xff7f, 0};
    case 78: return {0xff14, 0};
    case 94: return {'<', '>'};
    case 95: return {0xffc8, 0};
    case 96: return {0xffc9, 0};
    case 104: return {0xff8d, 0}; // keypad Enter
    case 105: return {0xffe4, 0};
    case 106: return {0xffaf, 0};
    case 108: return {0xffea, 0};
    default: return {};
    }
}
} // namespace xos::mwh::x11
