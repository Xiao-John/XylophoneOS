// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include "../src/kernel/arch/x86_64/execution_frame.hpp"
#include <array>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace ed = xos::execution_domain;
namespace ef = xos::arch::execution_frame;
using xos::u8;
using xos::u32;
using xos::u64;

static unsigned checks;
#define check(condition) do { ++checks; if (!(condition)) { \
    std::fprintf(stderr, "frame check failed at line %d: %s\n", __LINE__, #condition); \
    std::abort(); } } while (false)

static void put_u32(u8* output, u32 value) {
    for (unsigned i = 0; i < 4; ++i) output[i] = static_cast<u8>(value >> (8 * i));
}

static ed::frame_state valid_state() {
    ed::frame_state state{};
    state.version = 1;
    state.size = sizeof(state);
    state.profile = ed::profile_x86_64;
    state.binding = 101;
    state.token = 103;
    state.target_pid = 107;
    state.target_tid = 109;
    state.image_generation = 113;
    state.rflags = 0x202;
    state.instruction = 0x40001000;
    state.stack = 0x4001fff8;
    put_u32(state.fxsave + 24, 0x1f80);
    put_u32(state.fxsave + 28, 0xffbf);
    return state;
}

static void canonical_export() {
    std::array<u8, 512> source{};
    for (unsigned i = 0; i < source.size(); ++i)
        source[i] = static_cast<u8>((i * 73 + 19) % 255 + 1);
    put_u32(source.data() + 24, 0xffbf);
    const auto original = source;
    struct guarded_buffer {
        std::array<u8, 16> before;
        std::array<u8, 512> bytes;
        std::array<u8, 16> after;
    } output;
    std::memset(&output, 0xa5, sizeof(output));
    check(ef::export_fxsave(source.data(), output.bytes.data()));

    // Specify the architectural fields independently of the production byte
    // predicate: environment, eight 80-bit x87 values, sixteen XMM registers.
    std::array<u8, 512> expected{};
    std::memcpy(expected.data(), source.data(), 5);
    std::memcpy(expected.data() + 6, source.data() + 6, 22);
    expected[7] &= 7;
    put_u32(expected.data() + 28, 0xffbf);
    for (unsigned reg = 0; reg < 8; ++reg)
        std::memcpy(expected.data() + 32 + reg * 16, source.data() + 32 + reg * 16, 10);
    std::memcpy(expected.data() + 160, source.data() + 160, 16 * 16);
    check(output.bytes == expected);
    check(source == original);
    for (u8 value : output.before) check(value == 0xa5);
    for (u8 value : output.after) check(value == 0xa5);
    auto state = valid_state();
    std::memcpy(state.fxsave, output.bytes.data(), sizeof(state.fxsave));
    check(ef::valid_shape(state));
    std::puts("MWH_FRAME_HOST canonical_fxsave_fields_and_reserved_output PASS");
}

static void reserved_input() {
    const auto original = valid_state();
    unsigned rejected = 0;
    for (unsigned byte = 0; byte < 512; ++byte) {
        // Reserved byte ranges from the FXSAVE64 wire specification.
        const bool reserved = byte == 5 || byte >= 416 ||
            (byte >= 32 && byte < 160 && (byte - 32) % 16 >= 10);
        if (!reserved) continue;
        for (unsigned bit = 0; bit < 8; ++bit) {
            auto state = original;
            state.fxsave[byte] = static_cast<u8>(1u << bit);
            check(!ef::valid_shape(state));
            ++rejected;
        }
    }
    for (unsigned bit = 3; bit < 8; ++bit) {
        auto state = original;
        state.fxsave[7] |= static_cast<u8>(1u << bit);
        check(!ef::valid_shape(state));
        ++rejected;
    }
    check(rejected == (1 + 8 * 6 + 96) * 8 + 5);
    // Actual x87/FOP/XMM fields must remain representable, including pending
    // floating-point status. Shape validation must not discard user FP state.
    for (unsigned byte = 0; byte < 416; ++byte) {
        const bool data = byte < 5 || (byte >= 6 && byte < 24) ||
            (byte >= 32 && byte < 160 && (byte - 32) % 16 < 10) || byte >= 160;
        if (!data) continue;
        auto state = original;
        state.fxsave[byte] = byte == 7 ? 7 : 0xff;
        check(ef::valid_shape(state));
    }
    std::puts("MWH_FRAME_HOST every_reserved_fxsave_bit_rejected PASS");
}

static void mxcsr_boundaries() {
    check(ed::frame_mxcsr_mask == 0xffbf);
    const auto original = valid_state();
    for (unsigned bit = 0; bit < 32; ++bit) {
        const u32 value = u32{1} << bit;
        const bool permitted = bit < 16 && bit != 6;
        auto state = original;
        put_u32(state.fxsave + 24, value);
        check(ef::valid_shape(state) == permitted);

        std::array<u8, 512> source{};
        put_u32(source.data() + 24, value);
        // The source's reported hardware mask cannot authorize extra bits.
        put_u32(source.data() + 28, 0xffffffffu);
        const auto saved_source = source;
        std::array<u8, 512> output;
        output.fill(0xa5);
        const auto untouched = output;
        check(ef::export_fxsave(source.data(), output.data()) == permitted);
        check(source == saved_source);
        if (permitted) {
            check(ef::read_u32(output.data() + 24) == value);
            check(ef::read_u32(output.data() + 28) == 0xffbf);
        } else check(output == untouched);

        state = original;
        put_u32(state.fxsave + 28, 0xffbf ^ value);
        check(!ef::valid_shape(state));
    }
    for (u32 mask : {0u, 0x1f80u, 0xffffu, 0xffffffffu}) {
        auto state = original;
        put_u32(state.fxsave + 28, mask);
        check(!ef::valid_shape(state));
    }
    for (u32 value : {0u, 0x1f80u, 0xffbfu}) {
        auto state = original;
        put_u32(state.fxsave + 24, value);
        check(ef::valid_shape(state));
    }
    std::array<u8, 5> unaligned{0xa5, 0x78, 0x56, 0x34, 0x12};
    check(ef::read_u32(unaligned.data() + 1) == 0x12345678);
    std::puts("MWH_FRAME_HOST mxcsr_each_bit_fixed_mask_and_no_write_failure PASS");
}

static void strict_shape() {
    const auto original = valid_state();
    check(ef::valid_shape(original));
    for (u32 value : {0u, 2u, 0xffffffffu}) {
        auto state = original;
        state.version = value;
        check(!ef::valid_shape(state));
        state = original;
        state.profile = value;
        check(!ef::valid_shape(state));
    }
    for (u32 value : {0u, 767u, 769u, 0xffffffffu}) {
        auto state = original;
        state.size = value;
        check(!ef::valid_shape(state));
    }
    for (unsigned bit = 0; bit < 64; ++bit) {
        auto state = original;
        state.reserved = u64{1} << bit;
        check(!ef::valid_shape(state));
        for (unsigned slot = 0; slot < 5; ++slot) {
            state = original;
            state.reserved_tail[slot] = u64{1} << bit;
            check(!ef::valid_shape(state));
        }
    }
    for (unsigned bit = 0; bit < 32; ++bit) {
        auto state = original;
        state.flags = u32{1} << bit;
        check(!ef::valid_shape(state));
    }
    // IF and the architectural fixed bit are required; each other bit is
    // independently accepted/rejected against the documented profile.
    constexpr u64 allowed = 0x200cd5, fixed = 0x202;
    check(ed::frame_rflags_allowed == allowed && ed::frame_rflags_fixed == fixed);
    for (unsigned bit = 0; bit < 64; ++bit) {
        auto state = original;
        const u64 value = u64{1} << bit;
        state.rflags |= value;
        check(ef::valid_shape(state) == ((value & (allowed | fixed)) != 0));
        if (value & fixed) {
            state = original;
            state.rflags &= ~value;
            check(!ef::valid_shape(state));
        }
    }
    auto maximal = original;
    maximal.rflags = allowed | fixed;
    check(ef::valid_shape(maximal));
    std::puts("MWH_FRAME_HOST strict_header_flags_rflags_and_reserved_tail PASS");
}

struct register_pair {
    u64 xos::arch::interrupt_frame::*internal;
    u64 ed::frame_state::*wire;
};
static constexpr register_pair registers[] = {
    {&xos::arch::interrupt_frame::result, &ed::frame_state::rax},
    {&xos::arch::interrupt_frame::rbx, &ed::frame_state::rbx},
    {&xos::arch::interrupt_frame::rcx, &ed::frame_state::rcx},
    {&xos::arch::interrupt_frame::third, &ed::frame_state::rdx},
    {&xos::arch::interrupt_frame::second, &ed::frame_state::rsi},
    {&xos::arch::interrupt_frame::first, &ed::frame_state::rdi},
    {&xos::arch::interrupt_frame::rbp, &ed::frame_state::rbp},
    {&xos::arch::interrupt_frame::r8, &ed::frame_state::r8},
    {&xos::arch::interrupt_frame::r9, &ed::frame_state::r9},
    {&xos::arch::interrupt_frame::r10, &ed::frame_state::r10},
    {&xos::arch::interrupt_frame::r11, &ed::frame_state::r11},
    {&xos::arch::interrupt_frame::r12, &ed::frame_state::r12},
    {&xos::arch::interrupt_frame::r13, &ed::frame_state::r13},
    {&xos::arch::interrupt_frame::r14, &ed::frame_state::r14},
    {&xos::arch::interrupt_frame::r15, &ed::frame_state::r15},
    {&xos::arch::interrupt_frame::instruction, &ed::frame_state::instruction},
    {&xos::arch::interrupt_frame::rsp, &ed::frame_state::stack},
};

static void register_mapping() {
    xos::arch::interrupt_frame source;
    std::memset(&source, 0xa5, sizeof(source));
    auto wire = valid_state();
    const auto wire_original = wire;
    auto expected = wire;
    unsigned index = 0;
    for (auto pair : registers) {
        const u64 value = 0xfedcba9876543210ull ^ (u64{++index} * 0x0101010101010101ull);
        source.*pair.internal = value;
        expected.*pair.wire = value;
    }
    source.rflags = ~u64{0};
    expected.rflags = 0x200ed7;
    const auto original = source;
    ef::export_registers(source, wire);
    check(std::memcmp(&source, &original, sizeof(source)) == 0);
    check(std::memcmp(&wire, &expected, sizeof(wire)) == 0);
    check(wire.thread_pointer == wire_original.thread_pointer);

    xos::arch::interrupt_frame restored;
    std::memset(&restored, 0x5a, sizeof(restored));
    auto restored_expected = restored;
    for (auto pair : registers) restored_expected.*pair.internal = expected.*pair.wire;
    restored_expected.rflags = expected.rflags;
    const auto saved_wire = wire;
    ef::import_registers(wire, restored);
    check(std::memcmp(&restored, &restored_expected, sizeof(restored)) == 0);
    check(std::memcmp(&wire, &saved_wire, sizeof(wire)) == 0);
    check(restored.cs == 0x5a5a5a5a5a5a5a5aull);
    check(restored.ss == 0x5a5a5a5a5a5a5a5aull);
    check(restored.vector == 0x5a5a5a5a5a5a5a5aull);
    check(restored.error == 0x5a5a5a5a5a5a5a5aull);
    check(restored.rsp == source.rsp);
    // Also exercise every source RFLAGS bit independently: export sanitizes
    // while restore validation rejects unsupported input.
    for (unsigned bit = 0; bit < 64; ++bit) {
        source.rflags = u64{1} << bit;
        ef::export_registers(source, wire);
        check(wire.rflags == ((source.rflags & 0x200cd5) | 0x202));
        check(ef::valid_shape(wire));
    }
    std::puts("MWH_FRAME_HOST complete_gpr_mapping_internal_metadata_preserved PASS");
}

int main() {
    canonical_export();
    reserved_input();
    mxcsr_boundaries();
    strict_shape();
    register_mapping();
    std::printf("MWH_FRAME_HOST checks=%u PASS\n", checks);
}
