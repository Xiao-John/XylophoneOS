// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#pragma once
#include <xos/types.hpp>

namespace xos::arch {
inline constexpr u32 fpu_state_bytes = 32 * 16 + 16;
// Exception frame owned by EL1. The first 31 words are exactly x0..x30.
// For SVC, first retains the original x0 while result becomes the return value.
struct alignas(16) interrupt_frame {
    u64 result, second, third, gpr[28];
    u64 user_sp, instruction, status, syndrome, far;
    u64 origin, first, vector, error;
};
static_assert(sizeof(interrupt_frame) == 320);
static_assert(__builtin_offsetof(interrupt_frame, user_sp) == 248);
static_assert(__builtin_offsetof(interrupt_frame, instruction) == 256);
static_assert(__builtin_offsetof(interrupt_frame, syndrome) == 272);
static_assert(__builtin_offsetof(interrupt_frame, origin) == 288);
static_assert(__builtin_offsetof(interrupt_frame, vector) == 304);
} // namespace xos::arch
