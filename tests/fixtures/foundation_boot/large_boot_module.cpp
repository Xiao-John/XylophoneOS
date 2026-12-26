// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include <xos/sdk.hpp>

namespace {
// Volatile accesses keep this an actual guest memory check. The initialized
// extent crosses the retired 128 KiB staging boundary; the tail is ELF BSS.
const volatile xos::u8 payload[196608] = {0xa5};
volatile xos::u8 zero_tail[8192];
}

extern "C" int xos_user_main(const xos::startup_info*) {
    if (payload[0] != 0xa5) return 1;
    for (xos::u32 i = 1; i < sizeof(payload); ++i) if (payload[i]) return 2;
    for (xos::u32 i = 0; i < sizeof(zero_tail); ++i) if (zero_tail[i]) return 3;
    xos::sdk::print("FOUNDATION_BOOT_MODULE_OK bytes=196608 bss=8192\n");
    return 0;
}
