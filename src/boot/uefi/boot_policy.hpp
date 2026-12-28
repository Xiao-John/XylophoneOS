// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#pragma once
#include "uefi_types.hpp"

namespace xos::uefi {
struct boot_policy {
    u8 magic[8];
    u8 preferred, seconds, installed, reserved;
    u32 crc[2];

    bool valid() const {
        constexpr char signature[] = "XOSBOOT1";
        for (usize i = 0; i < sizeof(magic); ++i)
            if (magic[i] != signature[i]) return false;
        return preferred < 2 && seconds <= 30 && !reserved && installed <= 3 &&
            (installed & (1u << preferred)) && ((installed & 1) || !crc[0]) &&
            ((installed & 2) || !crc[1]);
    }
};
static_assert(sizeof(boot_policy) == 20);
static_assert(__builtin_offsetof(boot_policy, crc) == 12);

// EFI LoadOptions can also be opaque firmware data. Only an exact, bounded
// UTF-16 slot token is interpreted. Never pass a firmware path to file I/O.
inline int selected_slot(const efi_loaded_image_protocol& image) {
    constexpr char prefix[] = "xos-slot=";
    if (!image.load_options || (image.load_options_size & 1) ||
        image.load_options_size > 512 || reinterpret_cast<u64>(image.load_options) % 2) return -1;
    const auto* words = static_cast<const u16*>(image.load_options);
    usize end = image.load_options_size / 2;
    while (end && (!words[end - 1] || words[end - 1] == ' ')) --end;
    if (end < sizeof(prefix)) return -1;
    const usize begin = end - sizeof(prefix);
    if (begin && words[begin - 1] != ' ') return -1;
    for (usize i = 0; i < sizeof(prefix) - 1; ++i)
        if (words[begin + i] != prefix[i]) return -1;
    const u16 last = words[end - 1];
    return last == 'A' ? 0 : last == 'B' ? 1 : -1;
}
} // namespace xos::uefi
