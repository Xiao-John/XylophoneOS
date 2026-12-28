// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#pragma once
#include "cpu.hpp"

namespace xos::arch::gic_v3 {
// Single non-secure group 1 CPU interface. Combined priority drop/deactivate.
inline bool enable() {
    u64 value;
    asm volatile("mrs %0, icc_sre_el1" : "=r"(value));
    asm volatile("msr icc_sre_el1, %0\n isb" :: "r"(value | 1) : "memory");
    asm volatile("mrs %0, icc_sre_el1" : "=r"(value));
    if (!(value & 1)) return false;
    asm volatile("mrs %0, icc_ctlr_el1" : "=r"(value));
    asm volatile("msr icc_ctlr_el1, %0\n msr icc_pmr_el1, %1\n msr icc_bpr1_el1, xzr\n"
                 "msr icc_igrpen1_el1, %2\n isb"
                 :: "r"(value & ~u64{2}), "r"(u64{255}), "r"(u64{1}) : "memory");
    asm volatile("mrs %0, icc_igrpen1_el1" : "=r"(value));
    return value & 1;
}
inline u32 acknowledge() {
    u64 value;
    asm volatile("mrs %0, icc_iar1_el1\n dsb sy" : "=r"(value) :: "memory");
    return static_cast<u32>(value);
}
inline void complete(u32 token) {
    asm volatile("dsb sy\n msr icc_eoir1_el1, %0\n isb" :: "r"(u64{token}) : "memory");
}
}
