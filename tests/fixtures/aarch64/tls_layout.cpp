// SPDX-License-Identifier: LicenseRef-MITNC-1.0
// A low-alignment initialized template followed by a stricter NOBITS section.
#include <xos/thread_core.hpp>

namespace {
using namespace xos;
volatile u64 data = 1;
thread_local volatile u64 initialized = 3;
alignas(64) thread_local volatile u64 zeroed[5];

u64 check_layout(void*) {
    if ((reinterpret_cast<u64>(&zeroed[0]) & 63) || data != 1 || initialized != 3 ||
        zeroed[0] || zeroed[4]) return 1;
    initialized = 4;
    zeroed[4] = 5;
    return 0;
}
}

extern "C" int xos_user_main(const xos::startup_info*) {
    using namespace xos;
    if (check_layout(nullptr)) return 1;
    initialized = 6;
    zeroed[4] = 7;
    for (u32 i = 0; i < 3; ++i) {
        u64 tid = 0, result = 0;
        if (thread::create(tid, check_layout, nullptr) || thread::join(tid, result) ||
            result || initialized != 6 || zeroed[4] != 7) return 2;
    }
    sdk::print("ARM_TLS_LAYOUT_PASS tdata=8 tbss=64 reuse=3\n");
    return 0;
}
