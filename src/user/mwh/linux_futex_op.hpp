// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#pragma once
#include <xos/abi_types.hpp>

namespace xos::mwh {
// The legacy Linux futex syscall checks the signed bound after the first
// eligible wake. A zero limit in the native interface really does skip a queue.
constexpr u32 linux_wake_count(u64 raw) {
    return static_cast<i32>(raw) > 0 ? static_cast<u32>(raw) : 1u;
}

struct linux_wake_op {
    u32 operation, comparison, operand;
    i32 argument;

    static constexpr i32 signed_argument(u32 bits) {
        return static_cast<i32>(bits & 0x7ff) - static_cast<i32>(bits & 0x800);
    }
    explicit constexpr linux_wake_op(u32 code)
        : operation((code >> 28) & 7), comparison((code >> 24) & 15),
          operand((code >> 31) ? u32{1} << ((code >> 12) & 31) :
                                static_cast<u32>(signed_argument(code >> 12))),
          argument(signed_argument(code)) {}

    bool update(u32 old, u32& next) const {
        switch (operation) {
        case 0: next = operand; break;
        case 1: next = old + operand; break;
        case 2: next = old | operand; break;
        case 3: next = old & ~operand; break;
        case 4: next = old ^ operand; break;
        default: return false;
        }
        return true;
    }
    bool matches(i32 old) const {
        switch (comparison) {
        case 0: return old == argument;
        case 1: return old != argument;
        case 2: return old < argument;
        case 3: return old >= argument;
        case 4: return old <= argument;
        case 5: return old > argument;
        default: return false;
        }
    }
};
}
