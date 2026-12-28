// SPDX-License-Identifier: MIT AND LicenseRef-MITNC-1.0
// Historical MIT base and pre-migration Apache-2.0 grants are retained.
#pragma once
#include "cpu_time.hpp"
#include "smp.hpp"
#include "frame.hpp"
#include "execution_frame.hpp"
#include "interrupt_entry.hpp"
#include "interrupt_wait.hpp"
#define XOS_PC_RUNTIME 1
#define XOS_FOREIGN_DOMAIN 1
#define XOS_USER_CONSOLE 0
#define XOS_USER_TP_WRITABLE 0

namespace xos::arch {
inline constexpr char instruction_label[] = " rip=";
inline constexpr char fault_address_label[] = " cr2=";
inline constexpr bool aligned_instruction(u64) { return true; }
constexpr u32 user_code_selector = 0x2b;
constexpr u32 user_data_selector = 0x33;
// Status/control flags userspace may legitimately carry across an interrupt.
// IOPL, NT, VM, VIF, VIP, reserved, and high bits remain forbidden because
// restoring them from a kernel-owned IRET frame can fault or raise privilege.
constexpr u64 user_return_rflags_mask = 0x250fd7ull;
constexpr u64 user_return_rflags_required = 0x202ull;

void fpu_save(u8* state) {
    __asm__ volatile("fxsave64 (%0)" : : "r"(state) : "memory");
}

void fpu_restore(const u8* state) {
    __asm__ volatile("fxrstor64 (%0)" : : "r"(state) : "memory");
}

void fpu_init(u8* fpu_template) {
    u64 cr0 = 0;
    __asm__ volatile("mov %%cr0, %0" : "=r"(cr0));
    cr0 &= ~u64{0x0c}; // clear EM (2) and TS (3)
    cr0 |= 0x02;       // monitor coprocessor
    __asm__ volatile("mov %0, %%cr0" : : "r"(cr0) : "memory");
    u64 cr4 = 0;
    __asm__ volatile("mov %%cr4, %0" : "=r"(cr4));
    cr4 |= (u64{1} << 9) | (u64{1} << 10); // OSFXSR, OSXMMEXCPT
    __asm__ volatile("mov %0, %%cr4" : : "r"(cr4) : "memory");
    __asm__ volatile("fninit" : : : "memory");
    u32 mxcsr = 0x1f80;
    __asm__ volatile("ldmxcsr %0" : : "m"(mxcsr) : "memory");
    fpu_save(fpu_template);
}

u64 fault_location(const interrupt_frame&) {
    u64 value;
    __asm__ volatile("mov %%cr2, %0" : "=r"(value));
    return value;
}

bool random_word_supported() {
    u32 eax = 1, ebx = 0, ecx = 0, edx = 0;
    __asm__ volatile("cpuid" : "+a"(eax), "=b"(ebx), "+c"(ecx), "=d"(edx) :: "memory");
    return (ecx & (1u << 30)) != 0;
}

bool random_word(u64& value) {
    for (u32 attempt = 0; attempt < 10; ++attempt) {
        u8 ready = 0;
        __asm__ volatile("rdrand %0; setc %1" : "=&r"(value), "=qm"(ready) :: "cc");
        if (ready != 0) { return true; }
    }
    return false;
}

void set_thread_pointer(u64 pointer) {
    const u32 low = static_cast<u32>(pointer), high = static_cast<u32>(pointer >> 32);
    __asm__ volatile("wrmsr" : : "c"(0xc0000100u), "a"(low), "d"(high) : "memory");
}

bool valid_return_state(const interrupt_frame& frame) {
    // IRETQ requires canonical addresses. Native code and stacks also live in
    // the anonymous and extended thread arenas above the low image window.
    // Let the next user access fault normally (COW, lazy pages, pager or NX).
    constexpr u64 lower_half_end = u64{1} << 47;
    return frame.cs == user_code_selector && frame.ss == user_data_selector &&
        frame.instruction < lower_half_end && frame.rsp < lower_half_end &&
        (frame.rflags & ~user_return_rflags_mask) == 0 &&
        (frame.rflags & user_return_rflags_required) == user_return_rflags_required;
}

bool interrupted_user(const interrupt_frame& frame) { return (frame.cs & 3) == 3; }
void initial_frame(interrupt_frame& frame, u64 pc, u64 sp, u64 argument) {
    frame = {};
    frame.instruction = pc;
    frame.cs = user_code_selector;
    frame.rflags = user_return_rflags_required;
    frame.rsp = sp;
    frame.first = argument;
    frame.ss = user_data_selector;
}
void invalidate_user_page(u64 page) {
    __asm__ volatile("invlpg (%0)" :: "r"(page) : "memory");
}
} // namespace xos::arch
