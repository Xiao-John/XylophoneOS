// SPDX-License-Identifier: LicenseRef-MITNC-1.0
// Narrow PC Speaker operations; divisor sequencing stays in user space while
// the shared PIT command register remains kernel-owned.
#include "arch/x86_64/io.hpp"
#include <xos/platform.hpp>

namespace xos::platform {
void pc_speaker_prepare_tone() {
    // Channel 2, low/high divisor, mode 3, binary counting.
    arch::out_byte(0x43, 0xb6);
}

void pc_speaker_stop() {
    // Clear PIT2 gate and speaker data enable, preserving every other port bit.
    const u8 value = arch::in_byte(0x61);
    arch::out_byte(0x61, static_cast<u8>(value & ~0x03u));
}
}
