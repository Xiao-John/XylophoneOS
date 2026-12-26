// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#pragma once
#include <xos/types.hpp>

namespace xos::platform::pc {
inline constexpr u16 com1_port = 0x3f8, com1_length = 8;
inline constexpr u8 com1_irq = 4, keyboard_irq = 1, pointer_irq = 12;
inline constexpr u32 pic_base = 32, pic_count = 16;

inline constexpr bool device_irq(u64 vector) {
    return vector >= pic_base && vector < pic_base + pic_count &&
           vector != pic_base + keyboard_irq && vector != pic_base + com1_irq &&
           vector != pic_base + pointer_irq;
}
} // namespace xos::platform::pc
