// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include "arch/aarch64/task_backend.hpp"

namespace {
using namespace xos;

constexpr bool check_user_return() {
    constexpr u64 limit = 1ull << 47;
    arch::interrupt_frame frame{};
    frame.instruction = limit - 4;
    frame.user_sp = limit - 1;
    for (u64 flags = 0; flags != 16; ++flags) {
        for (u64 branch = 0; branch != 4; ++branch) {
            const u64 state = (flags << 28) | (branch << 10);
            frame.status = state;
            if (!arch::valid_return_state(frame)) return false;
            for (u32 bit = 0; bit != 64; ++bit) {
                if ((bit >= 28 && bit <= 31) || bit == 10 || bit == 11) continue;
                frame.status = state | (1ull << bit);
                if (arch::valid_return_state(frame)) return false;
            }
        }
    }
    frame.status = 0x20000800; // Saved at the target of BLR on Apple Silicon.
    frame.instruction = limit;
    if (arch::valid_return_state(frame)) return false;
    for (u64 offset = 1; offset != 4; ++offset) {
        frame.instruction = limit - 4 + offset;
        if (arch::valid_return_state(frame)) return false;
    }
    frame.instruction = 0x40000068;
    frame.user_sp = limit;
    return !arch::valid_return_state(frame);
}

static_assert(check_user_return());
}
