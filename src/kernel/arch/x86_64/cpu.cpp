// SPDX-License-Identifier: MIT AND LicenseRef-MITNC-1.0
// Historical MIT content and prior Apache-2.0 grants are retained.
#include <xos/platform.hpp>

namespace xos::arch {
const char* name() { return "x86_64"; }
[[noreturn]] void halt() {
    __asm__ volatile("cli" : : : "memory");
    platform::pc_speaker_stop();
    for (;;) {
        __asm__ volatile("hlt" : : : "memory");
    }
}
}
