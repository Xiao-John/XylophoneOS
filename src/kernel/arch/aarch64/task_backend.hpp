// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#pragma once
#include <xos/platform.hpp>
#include "frame.hpp"
#include "bootstrap.hpp"
#include "translation.hpp"
#include "cpu.hpp"

#define XOS_PC_RUNTIME 0
#define XOS_FOREIGN_DOMAIN 0
#define XOS_USER_TP_WRITABLE 1
#define XOS_USER_CONSOLE 1

namespace xos::arch {
inline constexpr char instruction_label[] = " elr=";
inline constexpr char fault_address_label[] = " far=";
inline constexpr bool aligned_instruction(u64 pc) { return !(pc & 3); }
extern "C" void arm_save_simd(u8*);
extern "C" void arm_restore_simd(const u8*);
inline void fpu_save(u8* state) { arm_save_simd(state); }
inline void fpu_restore(const u8* state) { arm_restore_simd(state); }
inline void fpu_init(u8* state) {
    u64 access;
    asm volatile("mrs %0, cpacr_el1" : "=r"(access));
    access |= 3ull << 20;
    asm volatile("msr cpacr_el1, %0\n isb" :: "r"(access) : "memory");
    for (u32 i = 0; i < fpu_state_bytes; ++i) state[i] = 0;
    fpu_restore(state);
}
inline bool interrupted_user(const interrupt_frame& frame) { return (frame.status & 31) == 0; }
inline constexpr bool valid_return_state(const interrupt_frame& frame) {
    // An exception at the target of BR/BLR can save a live PSTATE.BTYPE.
    // Keep those two bits for ERET along with NZCV. Require unmasked EL0t.
    constexpr u64 nzcv = 0xfull << 28, btype = 3ull << 10;
    constexpr u64 end = 1ull << 47;
    return !(frame.status & ~(nzcv | btype)) && frame.instruction < end &&
           !(frame.instruction & 3) && frame.user_sp < end;
}
inline void initial_frame(interrupt_frame& frame, u64 pc, u64 sp, u64 argument) {
    frame = {};
    frame.instruction = pc;
    frame.user_sp = sp;
    frame.result = argument;
}
inline u64 fault_location(const interrupt_frame& frame) { return frame.far; }
inline void invalidate_user_page(u64 page) { translation::invalidate(page); }
inline void set_thread_pointer(u64 value) {
    asm volatile("msr tpidr_el0, %0" :: "r"(value) : "memory");
}
inline u64 thread_pointer() {
    u64 value;
    asm volatile("mrs %0, tpidr_el0" : "=r"(value));
    return value;
}
inline bool random_word_supported() {
    u64 features;
    asm volatile("mrs %0, id_aa64isar0_el1" : "=r"(features));
    return (features >> 60) == 1;
}
inline bool random_word(u64& value) {
    // RNDR is present only on CPUs advertising FEAT_RNG.
    if (!random_word_supported()) return false;
    for (u32 attempt = 0; attempt < 10; ++attempt) {
        u32 ready;
        asm volatile("mrs %0, S3_3_C2_C4_0\n cset %w1, ne"
                     : "=&r"(value), "=r"(ready) :: "cc");
        if (ready) return true;
    }
    return false;
}
} // namespace xos::arch
