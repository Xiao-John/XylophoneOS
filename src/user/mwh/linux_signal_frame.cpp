// SPDX-License-Identifier: Apache-2.0
#include "linux_signal_frame.hpp"
#include <string.h>
#include <xos/process_abi.hpp>

namespace xos::mwh {
namespace {
namespace ed = execution_domain;

constexpr u64 red_zone = 128;
constexpr u64 fp_alignment = 64;
constexpr u64 handler_stack_bias = 8;
constexpr u64 context_ss_flags = 6; // UC_SIGCONTEXT_SS | UC_STRICT_RESTORE_SS.
constexpr u64 linux_segments = 0x002b000000000033; // CS and SS in Linux's wire layout.
constexpr u64 direction_flag = u64{1} << 10;
constexpr i32 stack_disabled = 2;

// Linux x86-64 kernel ABI. The kernel signal mask is one word. glibc's
// ucontext_t is larger and its private tail is not part of this wire layout.
struct saved_registers {
    u64 r8, r9, r10, r11, r12, r13, r14, r15;
    u64 rdi, rsi, rbp, rbx, rdx, rax, rcx;
    u64 rsp, rip, rflags, segments, error, trap, old_mask, fault_address;
    u64 fp_address, reserved[8];
};

struct linux_user_context {
    u64 flags, link, stack_address;
    i32 stack_flags;
    u32 stack_padding;
    u64 stack_size;
    saved_registers registers;
    u64 mask;
};

struct linux_signal_info {
    i32 signal, error, code;
    u32 alignment_padding;
    i32 sender_pid;
    u32 sender_uid;
    u8 unused[104];
};

struct linux_signal_frame {
    u64 restorer;
    linux_user_context context;
    linux_signal_info info;
    u8 fp[512];
};

static_assert(sizeof(saved_registers) == 256);
static_assert(__builtin_offsetof(saved_registers, rsp) == 120);
static_assert(__builtin_offsetof(saved_registers, fp_address) == 184);
static_assert(sizeof(linux_user_context) == 304);
static_assert(__builtin_offsetof(linux_user_context, registers) == 40);
static_assert(__builtin_offsetof(linux_user_context, mask) == 296);
static_assert(sizeof(linux_signal_info) == 128);
static_assert(__builtin_offsetof(linux_signal_info, sender_pid) == 16);
static_assert(__builtin_offsetof(linux_signal_info, sender_uid) == 20);
static_assert(__builtin_offsetof(linux_signal_frame, context) == 8);
static_assert(__builtin_offsetof(linux_signal_frame, info) == 312);
constexpr u64 frame_fp_offset = __builtin_offsetof(linux_signal_frame, fp);
static_assert(frame_fp_offset == 440);
static_assert((frame_fp_offset + handler_stack_bias) % fp_alignment == 0);
static_assert(sizeof(linux_signal_frame) == 952 && sizeof(linux_signal_frame) <= ed::copy_limit);

bool user_address(u64 address) {
    return address >= process_user_begin && address < process_user_end;
}

bool valid_stack(u64 address) {
    return address >= process_user_begin + sizeof(u64) && address <= process_user_end;
}

void put_u32(u8* output, u32 value) {
    memcpy(output, &value, sizeof(value));
}

void initialize_handler_fp(u8 (&fp)[512]) {
    memset(fp, 0, sizeof(fp));
    fp[0] = 0x7f;
    fp[1] = 0x03; // Reset x87 control word.
    put_u32(fp + 24, 0x1f80);
    put_u32(fp + 28, ed::frame_mxcsr_mask);
}

bool validate_fp(const u8 (&fp)[512]) {
    u32 mxcsr = 0, xstate_magic = 0;
    memcpy(&mxcsr, fp + 24, sizeof(mxcsr));
    memcpy(&xstate_magic, fp + 464, sizeof(xstate_magic));
    return !(mxcsr & ~ed::frame_mxcsr_mask) && xstate_magic != 0x46505853;
}

void normalize_fp(const u8 (&fp)[512], u8 (&output)[512]) {
    memset(output, 0, sizeof(output));
    memcpy(output, fp, 28);
    output[5] = 0;
    output[7] &= 7; // FOP is eleven bits.
    put_u32(output + 28, ed::frame_mxcsr_mask);
    for (u32 offset = 32; offset < 160; offset += 16)
        memcpy(output + offset, fp + offset, 10);
    memcpy(output + 160, fp + 160, 256);
}

}

bool write_signal_frame(target_copy copy, ed::frame_state& state,
                        u64 handler, u64 restorer, u32 signal, i32 code,
                        u64 old_mask, signal_frame_location& location) {
    if (!user_address(handler) || !user_address(restorer) ||
        !valid_stack(state.stack) || state.stack < process_user_begin + red_zone + sizeof(linux_signal_frame))
        return false;

    // Keep the interrupted red zone intact. The frame starts at 8 mod 64,
    // which aligns both the handler's call stack and its in-frame FXSAVE area.
    const u64 end_limit = state.stack - red_zone;
    const u64 last_base = end_limit - sizeof(linux_signal_frame);
    const u64 base = ((last_base - handler_stack_bias) & ~(fp_alignment - 1)) + handler_stack_bias;
    if (!valid_stack(base)) return false;

    linux_signal_frame frame{};
    frame.restorer = restorer;
    frame.context.flags = context_ss_flags;
    frame.context.stack_flags = stack_disabled;
    frame.context.mask = old_mask;
    frame.context.registers = {
        state.r8, state.r9, state.r10, state.r11, state.r12, state.r13, state.r14, state.r15,
        state.rdi, state.rsi, state.rbp, state.rbx, state.rdx, state.rax, state.rcx,
        state.stack, state.instruction, state.rflags, linux_segments, 0, 0, old_mask, 0,
        base + frame_fp_offset, {}
    };
    frame.info.signal = static_cast<i32>(signal);
    frame.info.code = code;
    frame.info.sender_pid = 1;
    frame.info.sender_uid = 1000;
    memcpy(frame.fp, state.fxsave, sizeof(frame.fp));
    if (copy(base, &frame, sizeof(frame), true) != sizeof(frame)) return false;

    state.stack = base;
    state.instruction = handler;
    state.rax = 0;
    state.rdi = signal;
    state.rsi = base + __builtin_offsetof(linux_signal_frame, info);
    state.rdx = base + __builtin_offsetof(linux_signal_frame, context);
    state.rflags &= ~direction_flag;
    initialize_handler_fp(state.fxsave);
    location.base = base;
    return true;
}

bool read_signal_frame(target_copy copy, ed::frame_state& state,
                       signal_frame_location location, u64& restored_mask) {
    const auto base = location.base;
    if (!valid_stack(base) || base > process_user_end - sizeof(linux_signal_frame) ||
        (base % fp_alignment) != handler_stack_bias || state.stack != base + sizeof(u64))
        return false;

    linux_signal_frame frame{};
    if (copy(base, &frame, sizeof(frame), false) != sizeof(frame)) return false;
    const auto& saved = frame.context.registers;
    constexpr auto allowed_flags = ed::frame_rflags_allowed | ed::frame_rflags_fixed;
    if (frame.context.flags != context_ss_flags || frame.context.stack_flags != stack_disabled ||
        frame.context.stack_address || frame.context.stack_size || saved.segments != linux_segments ||
        saved.fp_address != base + frame_fp_offset || !user_address(saved.rip) || !valid_stack(saved.rsp) ||
        (saved.rflags & ~allowed_flags) || (saved.rflags & ed::frame_rflags_fixed) != ed::frame_rflags_fixed ||
        !validate_fp(frame.fp))
        return false;

    state.r8 = saved.r8;
    state.r9 = saved.r9;
    state.r10 = saved.r10;
    state.r11 = saved.r11;
    state.r12 = saved.r12;
    state.r13 = saved.r13;
    state.r14 = saved.r14;
    state.r15 = saved.r15;
    state.rdi = saved.rdi;
    state.rsi = saved.rsi;
    state.rbp = saved.rbp;
    state.rbx = saved.rbx;
    state.rdx = saved.rdx;
    state.rax = saved.rax;
    state.rcx = saved.rcx;
    state.stack = saved.rsp;
    state.instruction = saved.rip;
    state.rflags = saved.rflags;
    normalize_fp(frame.fp, state.fxsave);
    restored_mask = frame.context.mask;
    return true;
}

}
