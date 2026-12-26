// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#pragma once
#include <xos/execution_domain_abi.hpp>
#include "frame.hpp"

namespace xos::arch::execution_frame {
namespace ed = execution_domain;
inline u32 read_u32(const u8* bytes) {
    return u32{bytes[0]} | (u32{bytes[1]} << 8) | (u32{bytes[2]} << 16) | (u32{bytes[3]} << 24);
}
inline bool fxsave_data_byte(u32 index) {
    return index < 5 || (index >= 6 && index < 28) ||
        (index >= 32 && index < 160 && (index - 32) % 16 < 10) ||
        (index >= 160 && index < 416);
}
inline bool export_fxsave(const u8* source, u8* output) {
    if (read_u32(source + 24) & ~ed::frame_mxcsr_mask) return false;
    for (u32 i = 0; i < 512; ++i) output[i] = fxsave_data_byte(i) ? source[i] : 0;
    output[7] &= 7; // FOP has eleven meaningful bits.
    for (u32 i = 0; i < 4; ++i) output[28 + i] = static_cast<u8>(ed::frame_mxcsr_mask >> (8 * i));
    return true;
}
inline bool valid_shape(const ed::frame_state& state) {
    if (state.version != 1 || state.size != sizeof(state) || state.reserved ||
        state.profile != ed::profile_x86_64 || state.flags ||
        (state.rflags & ~(ed::frame_rflags_allowed | ed::frame_rflags_fixed)) ||
        (state.rflags & ed::frame_rflags_fixed) != ed::frame_rflags_fixed) return false;
    for (u64 value : state.reserved_tail) if (value) return false;
    if (read_u32(state.fxsave + 24) & ~ed::frame_mxcsr_mask ||
        read_u32(state.fxsave + 28) != ed::frame_mxcsr_mask || (state.fxsave[7] & 0xf8)) return false;
    for (u32 i = 0; i < 512; ++i)
        if (!fxsave_data_byte(i) && !(i >= 28 && i < 32) && state.fxsave[i]) return false;
    return true;
}
inline void export_registers(const interrupt_frame& source, ed::frame_state& state) {
    state.rax = source.result; state.rbx = source.rbx; state.rcx = source.rcx; state.rdx = source.third;
    state.rsi = source.second; state.rdi = source.first; state.rbp = source.rbp;
    state.r8 = source.r8; state.r9 = source.r9; state.r10 = source.r10; state.r11 = source.r11;
    state.r12 = source.r12; state.r13 = source.r13; state.r14 = source.r14; state.r15 = source.r15;
    state.instruction = source.instruction; state.stack = source.rsp;
    state.rflags = (source.rflags & ed::frame_rflags_allowed) | ed::frame_rflags_fixed;
}
inline void import_registers(const ed::frame_state& state, interrupt_frame& output) {
    output.result = state.rax; output.rbx = state.rbx; output.rcx = state.rcx; output.third = state.rdx;
    output.second = state.rsi; output.first = state.rdi; output.rbp = state.rbp;
    output.r8 = state.r8; output.r9 = state.r9; output.r10 = state.r10; output.r11 = state.r11;
    output.r12 = state.r12; output.r13 = state.r13; output.r14 = state.r14; output.r15 = state.r15;
    output.instruction = state.instruction; output.rsp = state.stack; output.rflags = state.rflags;
}
}
