#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Exercise the production Linux thread consumer with a simulated sys128 backend."""
import argparse
import os
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]

EXECUTION_HEADER = r'''
#pragma once
#include <xos/execution_domain_abi.hpp>
namespace xos::execution_domain {
inline request make_request(operation action, u64 binding = 0, u64 token = 0) {
    request value{}; value.version = version; value.size = sizeof(value);
    value.action = action; value.binding = binding; value.token = token;
    return value;
}
i64 invoke(const request&, void* = nullptr);
}
namespace xos::sdk { i64 syscall(u64); }
'''

THREAD_HEADER = r'''
#pragma once
#include <xos/process_abi.hpp>
namespace xos {
inline constexpr u64 sys_clock_monotonic = 46;
}
'''

FIXTURE = r'''
#include <cassert>
#include <cstdio>
#include <cstring>
#include <map>
#include <memory>
#include <vector>
#include "linux_descriptors.hpp"
#include "linux_threads.cpp"
#include "linux_display.hpp"
using namespace xos;
namespace ed = xos::execution_domain;
struct native_wait { u64 tid, address; bool active; };
static std::vector<native_wait> waits;
static std::vector<u64> interrupted_tids;
static std::vector<u64> completion_values;
static u64 retired_binding;
static std::vector<ed::wait_seed> parked_seeds;
static std::vector<ed::update_seed> updates;
static u32 racing_stores;
static std::vector<u64> delays;
static i64 expected_delay_result;
static bool reject_delay;
static ed::frame_state captured, restored;
static constexpr u64 stack_base = 0x41000000;
static u8 user_stack[8192];
static u64 current_tid, next_native_tid = 101;
static u64 stale_interrupt_tid, exhausted_interrupt_tid;
static constexpr u64 saved_rax = 0xfedcba9876543210ull;
static int wakes;
static i64 monotonic_time;
namespace xos::sdk {
i64 syscall(u64 number) { return number == sys_clock_realtime ? 2000000000 : monotonic_time; }
}
namespace xos::mwh { void diagnostic(const char*, i64) {} }
namespace xos::execution_domain {
i64 invoke(const request& input, void*) {
    if (input.action == operation::word_update_wake) {
        assert(input.binding == 1 && input.token && input.length == sizeof(update_seed));
        const auto seed = *reinterpret_cast<const update_seed*>(input.buffer);
        assert(seed.version == 1 && seed.size == sizeof(seed) && !seed.reserved);
        updates.push_back(seed);
        if (seed.first < 4096 || seed.second < 4096 || (seed.first & 3) || (seed.second & 3))
            return static_cast<i64>(result::address);
        auto& word = *reinterpret_cast<u32*>(seed.second);
        if (racing_stores) {
            --racing_stores;
            ++word;
        }
        if (word != seed.expected) return static_cast<i64>(result::again);
        word = seed.desired;
        auto wake = make_request(operation::context_wake, input.binding, input.token);
        wake.address = seed.first;
        wake.length = seed.first_count;
        const auto first = invoke(wake);
        wake.address = seed.second;
        wake.length = seed.second_count;
        return first + invoke(wake);
    }
    if (input.action == operation::word_atomic) {
        if (input.address < 4096 || (input.address & 3)) return static_cast<i64>(result::address);
        auto* word = reinterpret_cast<u32*>(input.address);
        const u32 before = *word;
        if (input.flags == word_exchange ||
            (input.flags == word_compare_exchange && before == input.length))
            *word = static_cast<u32>(input.value);
        return before;
    }
    if (input.action == operation::context_prepare) return next_native_tid++;
    if (input.action == operation::context_interrupt) {
        assert(input.binding == 1 && !input.token && input.value);
        interrupted_tids.push_back(input.value);
        if (input.binding == retired_binding) return static_cast<i64>(result::stale);
        if (input.value == stale_interrupt_tid) return static_cast<i64>(result::stale);
        if (input.value == exhausted_interrupt_tid) return static_cast<i64>(result::resources);
        return 0;
    }
    if (input.action == operation::context_snapshot) {
        assert(input.binding == 1 && input.token && input.length == sizeof(frame_state));
        auto& state = *reinterpret_cast<frame_state*>(input.buffer);
        state = captured;
        return 0;
    }
    if (input.action == operation::context_restore) {
        assert(input.binding == 1 && input.token && input.length == sizeof(frame_state));
        restored = *reinterpret_cast<const frame_state*>(input.buffer);
        return 0;
    }
    if (input.action == operation::complete) {
        if (input.flags & complete_exit) retired_binding = input.binding;
        completion_values.push_back(input.value);
        return 0;
    }
    if (input.action == operation::context_start || input.action == operation::context_abort ||
        input.action == operation::context_finish || input.action == operation::thread_pointer) return 0;
    if (input.action == operation::context_delay) {
        assert(input.binding == 1 && input.token && !input.address && !input.flags);
        assert(static_cast<i64>(input.value) == expected_delay_result);
        if (reject_delay) return static_cast<i64>(result::resources);
        if (input.timeout_ns <= static_cast<u64>(monotonic_time)) return static_cast<i64>(result::timeout);
        delays.push_back(input.timeout_ns);
        return 0;
    }
    if (input.action == operation::context_park) {
        const auto& seed = *reinterpret_cast<const wait_seed*>(input.buffer);
        if (seed.address < 4096 || (seed.address & 3)) return static_cast<i64>(result::address);
        if (*reinterpret_cast<u32*>(seed.address) != seed.expected) return static_cast<i64>(result::again);
        if (seed.deadline_ns <= static_cast<u64>(monotonic_time)) return static_cast<i64>(result::timeout);
        parked_seeds.push_back(seed);
        waits.push_back({current_tid, seed.address, true});
        return 0;
    }
    if (input.action == operation::context_wake) {
        if (input.address < 4096 || (input.address & 3)) return static_cast<i64>(result::address);
        u32 count = 0;
        for (auto& wait : waits) if (wait.active && wait.address == input.address && count < input.length) {
            wait.active = false; ++count;
        }
        wakes += count;
        return count;
    }
    assert(false);
    return -1;
}
}
static i64 copy_target(u64 address, void* buffer, u64 length, bool write) {
    if (address < 4096) return -3;
    if (address >= stack_base && address < stack_base + sizeof(user_stack)) {
        if (length > stack_base + sizeof(user_stack) - address) return -3;
        address = reinterpret_cast<u64>(user_stack + (address - stack_base));
    }
    if (write) std::memcpy(reinterpret_cast<void*>(address), buffer, length);
    else std::memcpy(buffer, reinterpret_cast<const void*>(address), length);
    return length;
}
static xos::mwh::thread_result call(u64 tid, u64 number, u64 a = 0, u64 b = 0, u64 c = 0,
                                     u64 d = 0, u64 e = 0, u64 f = 0) {
    ed::event event{};
    event.target_tid = current_tid = tid; event.token = tid + 1;
    event.number = number;
    const u64 args[] = {a, b, c, d, e, f};
    std::memcpy(event.arguments, args, sizeof(args));
    return xos::mwh::linux_thread_call(1, event, copy_target);
}
static void expect_reply(xos::mwh::thread_result result, i64 value) {
    assert(result.action == xos::mwh::thread_action::reply && result.value == value);
}
static void reset() {
    using namespace xos::mwh;
    select_linux_process(0, false);
    for (auto& thread : threads) thread = {};
    *group = {};
    configure_linux_signal_frames(false);
    configure_linux_word_updates(false);
    updates.clear();
    racing_stores = 0;
    next_tid = 2; next_native_tid = 101;
    waits.clear(); wakes = 0;
    interrupted_tids.clear();
    completion_values.clear();
    retired_binding = 0;
    parked_seeds.clear();
    delays.clear();
    expected_delay_result = 0;
    reject_delay = false;
    monotonic_time = 1000000000;
    captured = {};
    captured.rax = saved_rax;
    captured.instruction = 0x40001002;
    captured.stack = stack_base + sizeof(user_stack);
    captured.rflags = 0x202;
    restored = {};
    stale_interrupt_tid = exhausted_interrupt_tid = 0;
    expect_reply(call(100, 186), 1);
    // The simulated backend owns stack/TLS validation; this test targets the
    // production consumer's publication, namespaces and robust exit policy.
    expect_reply(call(100, 56, required_clone_flags, 0x1000), 2);
    expect_reply(call(101, 186), 2);
}
static void namespaces() {
    reset();
    alignas(4) u32 word = 0;
    const auto address = reinterpret_cast<u64>(&word);
    assert(call(101, 202, address, 128, 0).action == xos::mwh::thread_action::consumed);
    expect_reply(call(100, 202, address, 0, 1), -95);
    expect_reply(call(100, 202, address, 1, 1), 0);
    assert(wakes == 0 && waits[0].active);
    expect_reply(call(100, 202, address, 129, 1), 1);
    assert(wakes == 1 && !waits[0].active);
    // A resumed thread's next event releases its conservative namespace claim.
    expect_reply(call(101, 186), 2);
    word = 1;
    expect_reply(call(100, 202, address, 0, 0), -11);
    std::puts("MWH_THREAD_HOST namespaces opposite_wake_zero mixed_wait_unsupported PASS");
}
static void futex_updates() {
    using namespace xos::mwh;
    reset();
    u32 first = 1, second = 0;
    const auto a = reinterpret_cast<u64>(&first);
    const auto b = reinterpret_cast<u64>(&second);
    expect_reply(call(100, 202, a, 133, 1, 1, b, 0), -38);
    configure_linux_word_updates(true);
    expect_reply(call(100, 202, a, 133 | 256, 1, 1, b, 0), -38);
    expect_reply(call(100, 202, a, 133, 1, 1, b + 1, 0), -22);
    expect_reply(call(100, 202, a, 133, 1, 1, 0, 0), -14);
    expect_reply(call(100, 202, a, 133, 1, 1, b, 0x50000000), -38);
    assert(updates.empty());
    expect_reply(call(100, 202, 0, 133, 1, 1, b, 0x10001000), -14);
    assert(!second);
    // Simulate a real user store after the load. Recompute both the ADD
    // operand result and signed comparison on every CAS retry.
    assert(call(101, 202, b, 128).action == thread_action::consumed);
    updates.clear();
    racing_stores = 1;
    expect_reply(call(100, 202, a, 133, 1, 2, b, 0x11003000), 1);
    assert(updates.size() == 2 && updates[0].desired == 3 && !updates[0].second_count &&
           updates[1].desired == 4 && updates[1].second_count == 2 && second == 4 && wakes == 1);
    updates.clear();
    racing_stores = 33;
    expect_reply(call(100, 202, a, 133, 1, 2, b, 0x10003000), -11);
    assert(updates.size() == 32 && second == 36 && wakes == 1);
    std::puts("MWH_THREAD_HOST wake_op_cas_recompute_bounded_contention PASS");

    reset();
    configure_linux_word_updates(true);
    expect_reply(call(100, 56, required_clone_flags, 0x2000), 3);
    assert(call(101, 202, a, 0, first).action == thread_action::consumed);
    assert(call(102, 202, b, 128, second).action == thread_action::consumed);
    expect_reply(call(100, 202, a, 133, 1, 1, b, 0x16003000), -38);
    assert(second == 39 && !wakes && !updates.back().first_count && !updates.back().second_count);
    expect_reply(call(100, 202, a, 133, 1, 0x7fffffff, b, 0x21000000), 1);
    assert(!updates.back().first_count && updates.back().second_count == 0x7fffffff);
    assert(waits[0].active && !waits[1].active);
    expect_reply(call(100, 202, a, 5, 0, 1, b, 0x21000000), 1);
    assert(updates.back().first_count == 1 && !updates.back().second_count);
    assert(!waits[0].active && wakes == 2);
    std::puts("MWH_THREAD_HOST wake_op_namespace_per_address_invalid_comparison PASS");

    for (u32 field = 0; field < 4096; ++field) {
        const i32 value = field < 2048 ? static_cast<i32>(field) : static_cast<i32>(field) - 4096;
        const linux_wake_op set((field << 12) | field);
        assert(set.argument == value && static_cast<i32>(set.operand) == value);
        const linux_wake_op shift(0x80000000u | (field << 12));
        assert(shift.operand == (1u << (field % 32)));
        for (i32 old : {-2147483647 - 1, -2048, -1, 0, 2047, 2147483647}) {
            const bool expected[] = {old == value, old != value, old < value, old >= value,
                                     old <= value, old > value};
            for (u32 cmp = 0; cmp < 6; ++cmp)
                assert(linux_wake_op((cmp << 24) | field).matches(old) == expected[cmp]);
        }
    }
    std::puts("MWH_THREAD_HOST wake_op_all_signed_fields_and_shift_counts PASS");
}
static void robust_pending() {
    reset();
    struct node { u64 next; u32 word, pad; } node{};
    struct head { u64 next; i64 offset; u64 pending; } head{};
    head.next = reinterpret_cast<u64>(&head);
    head.offset = __builtin_offsetof(struct node, word);
    head.pending = reinterpret_cast<u64>(&node);
    expect_reply(call(100, 273, reinterpret_cast<u64>(&head), 24), 0);
    const auto address = reinterpret_cast<u64>(&node.word);
    assert(call(101, 202, address, 0, 0).action == xos::mwh::thread_action::consumed);
    // Owner cleared word to zero, then exited before the userspace wake.
    assert(call(100, 60, 0).action == xos::mwh::thread_action::consumed);
    assert(wakes == 1 && !waits[0].active && node.word == 0);
    std::puts("MWH_THREAD_HOST robust_pending_unlocked_wake PASS");
}
static void robust_owned() {
    reset();
    struct node { u64 next; u32 word, pad; } node{};
    struct head { u64 next; i64 offset; u64 pending; } head{};
    head.next = reinterpret_cast<u64>(&node);
    head.offset = __builtin_offsetof(struct node, word);
    node.next = reinterpret_cast<u64>(&head);
    node.word = 0x80000001u;
    expect_reply(call(100, 273, reinterpret_cast<u64>(&head), 24), 0);
    assert(call(101, 202, reinterpret_cast<u64>(&node.word), 0, node.word).action ==
           xos::mwh::thread_action::consumed);
    assert(call(100, 60, 0).action == xos::mwh::thread_action::consumed);
    assert(node.word == 0xc0000000u && wakes == 1 && !waits[0].active);
    std::puts("MWH_THREAD_HOST robust_owned_owner_dead_wake PASS");
}
static void signal_pending_before_park() {
    using namespace xos::mwh;
    reset();
    expect_reply(call(100, 234, 1, 2, 10), -38);
    configure_linux_signal_frames(true);
    expect_reply(call(100, 234, 1, 3, 0), -3);
    expect_reply(call(100, 234, 1, 2, 0), 0);
    expect_reply(call(100, 234, 1, 2, 32), -95);

    u64 blocked = u64{1} << 9, pending = 0;
    const auto blocked_address = reinterpret_cast<u64>(&blocked);
    const auto pending_address = reinterpret_cast<u64>(&pending);
    expect_reply(call(101, 14, 0, blocked_address, 0, 8), 0);
    expect_reply(call(100, 234, 1, 2, 10), 0);
    expect_reply(call(100, 234, 1, 2, 10), 0);
    expect_reply(call(100, 127, pending_address, 8), 0);
    assert(!pending);
    expect_reply(call(101, 127, pending_address, 8), 0);
    assert(pending == blocked);

    expect_reply(call(101, 14, 1, blocked_address, 0, 8), 0);
    alignas(4) u32 word = 17;
    const auto address = reinterpret_cast<u64>(&word);
    expect_reply(call(101, 202, address, 128, 18), -11);
    expect_reply(call(101, 202, address, 128, 17), -4);
    assert(waits.empty());

    signal_action handler{0x40001000, 0xffffffff84000000ull, 0x40002000, 0};
    expect_reply(call(101, 13, 2, reinterpret_cast<u64>(&handler), 0, 8), 0);
    auto& target = threads[1];
    target.signal_depth = signal_depth_limit;
    target.pending_signals = signal_bit(2) | signal_bit(9);
    assert(next_signal(target, 0).number == 9);
    assert(target.pending_signals == (signal_bit(2) | signal_bit(9)));
    std::puts("MWH_THREAD_HOST signal_pending_isolated_futex_interrupted_before_park PASS");
}
static void asynchronous_signal_routing() {
    using namespace xos::mwh;
    reset();
    const auto user = signal_bit(10);
    const auto ignored = signal_bit(17);
    configure_linux_signal_frames(true);
    expect_reply(call(100, 234, 1, 2, 10), 0);
    assert(interrupted_tids.empty() && threads[1].pending_signals == user);
    threads[1].pending_signals = 0;

    configure_linux_signal_frames(true, true);
    threads[1].signal_mask = user;
    expect_reply(call(100, 234, 1, 2, 10), 0);
    expect_reply(call(100, 234, 1, 2, 17), 0);
    assert(interrupted_tids.empty() && threads[1].pending_signals == user);
    assert(!(threads[1].pending_signals & ignored));

    threads[1].signal_mask = threads[1].pending_signals = 0;
    stale_interrupt_tid = 101;
    expect_reply(call(100, 200, 2, 10), -3);
    assert(!threads[1].pending_signals);
    stale_interrupt_tid = 0;
    exhausted_interrupt_tid = 101;
    expect_reply(call(100, 200, 2, 10), -11);
    assert(!threads[1].pending_signals);
    exhausted_interrupt_tid = 0;
    expect_reply(call(100, 200, 2, 10), 0);
    assert(interrupted_tids.back() == 101 && threads[1].pending_signals == user);
    threads[1].pending_signals = 0;

    expect_reply(call(100, 56, required_clone_flags, 0x1000), 3);
    threads[0].signal_mask = user;
    stale_interrupt_tid = 101;
    expect_reply(call(100, 62, 1, 10), 0);
    assert(interrupted_tids.back() == 102 && group->targets[9] == 102);
    threads[0].signal_mask = 0;
    assert(!next_signal(threads[0], 0).number && next_signal(threads[2], 0).number == 10);
    u64 mask = user;
    expect_reply(call(102, 14, 0, reinterpret_cast<u64>(&mask), 0, 8), 0);
    assert(interrupted_tids.back() == 100 && group->targets[9] == 100);
    assert(next_signal(threads[0], 0).number == 10);
    assert(call(100, 60, 0).action == thread_action::consumed);
    assert(!group->targets[9] && group->pending == user);
    std::puts("MWH_THREAD_HOST async_targeted_and_shared_signal_routing PASS");
}
static void asynchronous_signal_passthrough() {
    using namespace xos::mwh;
    reset();
    configure_linux_signal_frames(true, true);
    ed::event event{};
    event.binding = 1;
    event.target_tid = 101;
    event.token = 111;
    alignas(4) u32 word = 17;
    const auto address = reinterpret_cast<u64>(&word);
    threads[1].wait = {address, ed::deadline_infinite, word, true};
    assert(linux_signal_on_interrupt(1, event, ed::event_kind::running, copy_target).action ==
        thread_action::consumed);
    assert(!threads[1].wait.address && completion_values.back() == saved_rax);
    assert(linux_signal_on_interrupt(1, event, ed::event_kind::word_wait, copy_target).action ==
        thread_action::fatal);
    // A SIG_IGN change between capture and receive discards the signal.
    // Retry the comparison with the old absolute deadline, even after delay.
    linux_timespec duration{2, 0};
    assert(call(101, 202, address, 128, word, reinterpret_cast<u64>(&duration)).action ==
           thread_action::consumed);
    expect_reply(call(100, 234, 1, 2, 10), 0);
    signal_action ignore{1, 0, 0, 0};
    expect_reply(call(100, 13, 10, reinterpret_cast<u64>(&ignore), 0, 8), 0);
    event.token = 112;
    monotonic_time += 500000000;
    waits.back().active = false;
    assert(linux_signal_on_interrupt(1, event, ed::event_kind::word_wait, copy_target).action ==
        thread_action::consumed);
    assert(threads[1].wait.address == address && completion_values.size() == 1);
    assert(parked_seeds.size() == 2 && parked_seeds.back().deadline_ns == 3000000000ull);
    for (const auto& seed : parked_seeds) assert(seed.address == address && seed.expected == 17);
    monotonic_time = 3000000000;
    event.token = 113;
    waits.back().active = false;
    assert(linux_signal_on_interrupt(1, event, ed::event_kind::word_wait, copy_target).action ==
        thread_action::consumed);
    assert(!threads[1].wait.address && completion_values.back() == static_cast<u64>(-110));
    std::puts("MWH_THREAD_HOST async_running_rax_and_discarded_wait_deadline PASS");
}
static void signal_restart_before_park() {
    using namespace xos::mwh;
    for (const auto operation : {128u, 137u}) {
        reset();
        configure_linux_signal_frames(true, true);
        alignas(4) u32 word = 7;
        const auto address = reinterpret_cast<u64>(&word);
        signal_action action{0x40008000, signal_restorer | signal_restart, 0x40009000, 0};
        expect_reply(call(100, 13, 10, reinterpret_cast<u64>(&action), 0, 8), 0);
        expect_reply(call(100, 234, 1, 2, 10), 0);
        ed::event event{};
        event.binding = 1;
        event.target_tid = 101;
        event.token = 205;
        event.number = captured.rax = linux_futex;
        event.arguments[0] = captured.rdi = address;
        event.arguments[1] = captured.rsi = operation;
        event.arguments[2] = captured.rdx = word;
        event.arguments[5] = captured.r9 = 0xffffffff;
        const auto result = linux_thread_call(1, event, copy_target);
        expect_reply(result, -4);
        assert(parked_seeds.empty());
        assert(linux_signal_on_reply(1, event, copy_target, result.value).action == thread_action::consumed);
        assert(restored.instruction == action.handler);
        // Enter sigreturn using a fresh trap, as the glibc restorer would.
        captured = restored;
        captured.stack += sizeof(u64);
        assert(call(101, 15).action == thread_action::consumed);
        assert(restored.rax == linux_futex && restored.instruction == 0x40001000);
        assert(restored.rsi == operation && restored.rdi == address && restored.rdx == word);
        assert(!threads[1].signal_depth && !threads[1].pending_signals);
    }
    std::puts("MWH_THREAD_HOST restart_before_park_roundtrip PASS");
}
static void signal_stack_policy() {
    using namespace xos::mwh;
    reset();
    signal_stack request{stack_base + 1024, 0, 123, 4096}, old{};
    const auto input = reinterpret_cast<u64>(&request), output = reinterpret_cast<u64>(&old);
    expect_reply(call(100, 131, input), -38);
    configure_linux_signal_frames(true, true);
    expect_reply(call(100, 131), 0);
    expect_reply(call(100, 131, 1, output), -14);
    expect_reply(call(100, 131, input, input), 0);
    assert(request.flags == stack_disabled && !request.size && !request.address && !request.padding);
    expect_reply(call(100, 131, 0, output), 0);
    assert(!old.flags && old.address == stack_base + 1024 && old.size == 4096 && !old.padding);
    expect_reply(call(100, 56, required_clone_flags, 0x1000), 3);
    expect_reply(call(102, 131, 0, output), 0);
    assert(old.flags == stack_disabled && !old.size);
    auto& current = threads[0].alternate;
    assert(!current.query(current.address).flags);
    assert(current.query(current.address + 1).flags == stack_onstack);
    captured.stack = current.address + current.size;
    expect_reply(call(100, 131, 0, output), 0);
    assert(old.flags == stack_onstack && !current.query(captured.stack + 1).flags);
    expect_reply(call(100, 131, input), -1);
    captured.stack += 8;
    request = {stack_base, 3, 0, 2048};
    expect_reply(call(100, 131, input), -22);
    request = {stack_base, 0, 0, 2047};
    expect_reply(call(100, 131, input), -12);
    request = {process_user_end - 2047, 0, 0, 2048};
    expect_reply(call(100, 131, input), -14);
    request = {stack_base, 0, 0, ~u64{0}};
    expect_reply(call(100, 131, input), -14);
    assert(current.address == stack_base + 1024 && current.size == 4096);
    request = {stack_base, stack_autodisarm, 0, 2048};
    expect_reply(call(100, 131, input, 1), -14);
    assert(current.size == 2048 && current.query(stack_base + 1).flags == stack_autodisarm);
    request = {stack_base, stack_disabled, 1, 4096};
    expect_reply(call(100, 131, input, output), 0);
    assert(old.flags == stack_autodisarm && old.size == 2048);
    assert(current.flags == stack_disabled && !current.address && !current.size && !current.padding);
    std::puts("MWH_THREAD_HOST altstack_bounds_errors_and_isolation PASS");
}
static void signal_stack_frames() {
    using namespace xos::mwh;
    reset();
    const signal_delivery delivery{0x40008000, 0x40009000, 123, 10, -6, true};
    const signal_stack area{stack_base + 1001, stack_autodisarm, 0, 4096};
    std::memset(user_stack, 0xab, sizeof(user_stack));
    auto state = captured;
    signal_frame_location outer{}, inner{};
    assert(write_signal_frame(copy_target, state, delivery, area, disabled_stack, outer));
    assert(area.contains(outer.base) && outer.base % 64 == 8 &&
           outer.base + 952 <= area.address + area.size);
    state.stack -= 64;
    const auto nested_sp = state.stack;
    assert(write_signal_frame(copy_target, state, delivery, disabled_stack, outer.bounds, inner));
    assert(area.contains(inner.base) && inner.base + 952 <= nested_sp - 128);
    for (u64 offset = nested_sp - 128; offset < outer.base; ++offset)
        assert(user_stack[offset - stack_base] == 0xab);
    // Even when autodisarmed, a nested handler cannot cross the old stack's floor.
    u8 previous[sizeof(user_stack)];
    std::memcpy(previous, user_stack, sizeof(previous));
    auto low = state;
    low.stack = area.address + 1024;
    signal_frame_location failed{};
    assert(!write_signal_frame(copy_target, low, delivery, disabled_stack, inner.bounds, failed));
    assert(!std::memcmp(previous, user_stack, sizeof(previous)) && !failed.base);
    signal_stack registration = disabled_stack;
    u64 mask = 0;
    state.stack += 8;
    assert(read_signal_frame(copy_target, state, inner, mask, registration));
    assert(registration.flags == stack_disabled && state.stack == nested_sp);
    state.stack = outer.base + 8;
    assert(read_signal_frame(copy_target, state, outer, mask, registration));
    assert(registration.flags == stack_autodisarm && registration.address == area.address &&
           registration.size == area.size && mask == 123 && state.stack == captured.stack);
    std::puts("MWH_THREAD_HOST altstack_nested_red_zone_and_disarmed_overflow PASS");
    for (bool onstack : {false, true}) {
        auto test = delivery;
        test.onstack = onstack;
        state = captured;
        registration = {stack_base, 0, 0, 4096};
        assert(write_signal_frame(copy_target, state, test, registration, disabled_stack, outer));
        const u64 replacement = stack_base + 4096;
        // The uc_stack wire starts 16 bytes into the context passed in RDX.
        std::memcpy(user_stack + (state.rdx - stack_base) + 16, &replacement, sizeof(replacement));
        state.stack += 8;
        assert(read_signal_frame(copy_target, state, outer, mask, registration));
        assert(registration.address == (onstack ? stack_base : replacement));
        assert(state.stack == captured.stack);
    }
    std::puts("MWH_THREAD_HOST altstack_restore_uses_restorer_sp PASS");
}
static void sleep_deadlines() {
    using namespace xos::mwh;
    reset();
    configure_linux_signal_frames(true, true);
    linux_timespec request{1, 123}, output{-7, -9};
    const auto input = reinterpret_cast<u64>(&request), remaining = reinterpret_cast<u64>(&output);
    expect_reply(call(101, 35, input, remaining), -38);
    configure_linux_signal_frames(true, true, true);
    expect_reply(call(101, 230, 2, 0, input), -22);
    expect_reply(call(101, 230, 1, 2, input), -22);
    expect_reply(call(101, 35, 1), -14);
    request = {18446744073, 709551615};
    expect_reply(call(101, 35, input), -22);
    expect_reply(call(101, 230, 1, 1, input), -22);
    request = {0, 0};
    expect_reply(call(101, 35, input, 1), 0);
    expect_reply(call(101, 230, 0, 1, input, 1), 0);
    assert(delays.empty());
    request = {3, 123};
    assert(call(101, 230, 0, 1, input, 1).action == thread_action::consumed);
    assert(delays.back() == 2000000123 && !threads[1].delay.remainder);
    // No deliverable signal remains after capture. Retrying the original
    // request must not reread the timespec or change the duration.
    ed::event event{};
    event.binding = 1; event.token = 201; event.target_tid = 101;
    monotonic_time += 100000000;
    request = {-1, 900};
    assert(linux_signal_on_interrupt(1, event, ed::event_kind::deadline_wait, copy_target).action ==
           thread_action::consumed);
    assert(delays.size() == 2 && delays.back() == delays.front());
    monotonic_time = static_cast<i64>(delays.front());
    ++event.token;
    assert(linux_signal_on_interrupt(1, event, ed::event_kind::deadline_wait, copy_target).action ==
           thread_action::consumed);
    assert(!threads[1].delay.deadline && completion_values.size() == 1 && !completion_values.back());
    assert(linux_signal_on_interrupt(1, event, ed::event_kind::deadline_wait, copy_target).action ==
           thread_action::fatal);
    std::puts("MWH_THREAD_HOST sleep_validation_and_original_deadline PASS");

    for (bool before_park : {true, false}) {
        reset();
        configure_linux_signal_frames(true, true, true);
        signal_action action{0x40008000, signal_restorer | signal_restart, 0x40009000, 0};
        expect_reply(call(100, 13, 10, reinterpret_cast<u64>(&action), 0, 8), 0);
        if (before_park) expect_reply(call(100, 234, 1, 2, 10), 0);
        request = {3, 123};
        output = {-7, -9};
        captured.rax = 35;
        auto result = call(101, 35, input, remaining);
        assert(output.seconds == -7 && output.nanoseconds == -9);
        if (before_park) {
            expect_reply(result, -4);
            assert(delays.empty());
            assert(linux_signal_on_reply(1, event, copy_target, result.value).action == thread_action::consumed);
        } else {
            assert(result.action == thread_action::consumed && delays.size() == 1);
            monotonic_time += 750000000;
            expect_reply(call(100, 234, 1, 2, 10), 0);
            assert(linux_signal_on_interrupt(1, event, ed::event_kind::deadline_wait, copy_target).action ==
                   thread_action::consumed);
        }
        assert(output.seconds == (before_park ? 3 : 2) && output.nanoseconds == (before_park ? 123 : 250000123));
        captured = restored;
        captured.stack += 8;
        assert(call(101, 15).action == thread_action::consumed);
        assert(restored.instruction == 0x40001002 && static_cast<i64>(restored.rax) == -4);
    }
    std::puts("MWH_THREAD_HOST sleep_interruption_before_after_park_never_restarts PASS");
}
static void signal_suspension() {
    using namespace xos::mwh;
    reset();
    configure_linux_signal_frames(true, true);
    u64 original = signal_bit(10), temporary = signal_bit(12) | unblockable_signals;
    const auto input = reinterpret_cast<u64>(&temporary);
    expect_reply(call(101, 34), -38);
    expect_reply(call(101, 130, input, 8), -38);
    configure_linux_signal_frames(true, true, true);
    auto& child = threads[1];
    child.signal_mask = original;
    expect_reply(call(101, 130, input, 16), -22);
    expect_reply(call(101, 130, 1, 8), -14);
    child.signal_depth = signal_depth_limit;
    expect_reply(call(101, 130, input, 8), -11);
    child.signal_depth = 0;
    reject_delay = true;
    expect_reply(call(101, 130, input, 8), -11);
    assert(child.signal_mask == original && !child.delay.deadline && delays.empty());
    reject_delay = false;

    signal_action action{0x40008000, signal_restorer | signal_restart, 0x40009000, signal_bit(14)};
    expect_reply(call(100, 13, 10, reinterpret_cast<u64>(&action), 0, 8), 0);
    expect_reply(call(100, 234, 1, 2, 10), 0);
    assert(child.pending_signals == original && interrupted_tids.empty());
    captured.rax = 130;
    ed::event event{};
    event.binding = 1; event.token = 201; event.target_tid = 101;
    expect_reply(call(101, 130, input, 8), -4);
    assert(child.signal_mask == signal_bit(12) && delays.empty());
    assert(linux_signal_on_reply(1, event, copy_target, -4).action == thread_action::consumed);
    assert(child.signal_mask == (signal_bit(12) | signal_bit(10) | signal_bit(14)));
    assert(!child.delay.deadline && !child.pending_signals);
    captured = restored;
    captured.stack += 8;
    assert(call(101, 15).action == thread_action::consumed);
    assert(child.signal_mask == original && !child.signal_depth);
    assert(static_cast<i64>(restored.rax) == -4 && restored.instruction == 0x40001002);
    std::puts("MWH_THREAD_HOST suspend_pending_before_park_and_restored_mask PASS");

    assert(call(101, 130, input, 8).action == thread_action::consumed);
    assert(child.signal_mask == signal_bit(12) && child.delay.saved_mask == original);
    assert(delays.size() == 1 && delays[0] == ed::deadline_infinite);
    temporary = 0; // Input was copied before parking.
    expect_reply(call(100, 234, 1, 2, 10), 0);
    assert(interrupted_tids.size() == 1 && interrupted_tids.back() == 101);
    signal_action ignore{1, 0, 0, 0};
    expect_reply(call(100, 13, 10, reinterpret_cast<u64>(&ignore), 0, 8), 0);
    assert(linux_signal_on_interrupt(1, event, ed::event_kind::deadline_wait, copy_target).action ==
           thread_action::consumed);
    assert(child.signal_mask == signal_bit(12) && child.delay.saved_mask == original);
    assert(delays.size() == 2 && delays.back() == ed::deadline_infinite && completion_values.empty());
    reject_delay = true;
    ++event.token;
    assert(linux_signal_on_interrupt(1, event, ed::event_kind::deadline_wait, copy_target).action ==
           thread_action::consumed);
    assert(child.signal_mask == original && !child.delay.deadline);
    assert(completion_values.size() == 1 && static_cast<i64>(completion_values.back()) == -11);
    std::puts("MWH_THREAD_HOST suspend_discard_rearm_and_failed_park_rollback PASS");
}
static void signal_waiting() {
    using namespace xos::mwh;
    reset();
    auto& child = threads[1];
    u64 mask = signal_bit(10), selected = mask | unblockable_signals;
    linux_signal_info info{};
    linux_timespec timeout{0, 0};
    const auto input = reinterpret_cast<u64>(&selected);
    const auto output = reinterpret_cast<u64>(&info);
    const auto time = reinterpret_cast<u64>(&timeout);
    child.signal_mask = mask;
    threads[0].signal_mask = mask;
    expect_reply(call(101, 128, input, output, time, 8), -38);
    configure_linux_signal_frames(true, true, true);
    expected_delay_result = -11;
    expect_reply(call(101, 128, input, output, time, 16), -22);
    expect_reply(call(101, 128, 1, output, time, 8), -14);
    expect_reply(call(101, 128, input, output, 1, 8), -14);
    selected |= signal_bit(32);
    expect_reply(call(101, 128, input, output, time, 8), -95);
    selected &= ~signal_bit(32);
    expect_reply(call(100, 62, 1, 10), 0);
    expect_reply(call(100, 234, 1, 2, 10), 0);
    expect_reply(call(100, 234, 1, 2, 10), 0);
    assert(interrupted_tids.empty());
    timeout.nanoseconds = 1000000000;
    expect_reply(call(101, 128, input, output, time, 8), -22);
    assert(child.pending_signals == mask && group->pending == mask);
    timeout.nanoseconds = 0;
    expect_reply(call(101, 128, input, output, time, 8), 10);
    assert(info.signal == 10 && !info.error && info.code == -6 && info.sender_pid == 1 && info.sender_uid == 1000);
    for (auto byte : info.unused) assert(byte == 0);
    assert(!child.pending_signals && group->pending == mask);
    expect_reply(call(101, 128, input, 1, time, 8), -14);
    assert(!group->pending);
    expect_reply(call(101, 128, input, 1, time, 8), -11);
    assert(delays.empty() && child.signal_mask == mask);
    std::puts("MWH_THREAD_HOST sigwait_queue_priority_coalescing_and_copy_order PASS");

    ed::event event{};
    event.binding = 1; event.token = 301; event.target_tid = 101;
    reject_delay = true;
    expect_reply(call(101, 128, input, output, 0, 8), -11);
    assert(!child.delay.deadline && child.signal_mask == mask);
    reject_delay = false;
    assert(call(101, 128, input, output, 0, 8).action == thread_action::consumed);
    assert(child.delay.collecting() && child.delay.wanted == mask && !child.delay.suspended());
    assert(delays.back() == ed::deadline_infinite);
    selected = 0;
    expect_reply(call(100, 62, 1, 10), 0);
    assert(interrupted_tids.size() == 1 && interrupted_tids.back() == 101 && group->targets[9] == 101);
    assert(linux_signal_on_interrupt(1, event, ed::event_kind::deadline_wait, copy_target).action ==
           thread_action::consumed);
    assert(completion_values.back() == 10 && info.signal == 10 && info.code == 0);
    assert(!group->pending && !group->targets[9] && !child.delay.deadline);
    assert(!child.signal_depth && child.signal_mask == mask);
    selected = mask;
    assert(call(101, 128, input, 1, 0, 8).action == thread_action::consumed);
    expect_reply(call(100, 234, 1, 2, 10), 0);
    ++event.token;
    assert(linux_signal_on_interrupt(1, event, ed::event_kind::deadline_wait, copy_target).action ==
           thread_action::consumed);
    assert(static_cast<i64>(completion_values.back()) == -14 && !child.pending_signals);
    std::puts("MWH_THREAD_HOST sigwait_process_claim_copied_set_and_late_output_fault PASS");

    timeout.nanoseconds = 100;
    assert(call(101, 128, input, output, time, 8).action == thread_action::consumed);
    const auto deadline = delays.back();
    assert(deadline == 1000000100);
    expect_reply(call(100, 234, 1, 2, 10), 0);
    signal_action ignore{1, 0, 0, 0};
    expect_reply(call(100, 13, 10, reinterpret_cast<u64>(&ignore), 0, 8), 0);
    monotonic_time += 50;
    ++event.token;
    assert(linux_signal_on_interrupt(1, event, ed::event_kind::deadline_wait, copy_target).action ==
           thread_action::consumed);
    assert(delays.back() == deadline && child.delay.collecting() && !child.pending_signals);
    monotonic_time += 50;
    ++event.token;
    assert(linux_signal_on_interrupt(1, event, ed::event_kind::deadline_wait, copy_target).action ==
           thread_action::consumed);
    assert(static_cast<i64>(completion_values.back()) == -11 && !child.delay.deadline);
    // A blocked, ignored ordinary signal is still available to the waiter.
    assert(call(101, 128, input, 0, 0, 8).action == thread_action::consumed);
    expect_reply(call(100, 234, 1, 2, 10), 0);
    ++event.token;
    assert(linux_signal_on_interrupt(1, event, ed::event_kind::deadline_wait, copy_target).action ==
           thread_action::consumed);
    assert(completion_values.back() == 10 && !child.pending_signals);
    std::puts("MWH_THREAD_HOST sigwait_ignored_rearm_original_deadline_and_expiry PASS");

    reset();
    configure_linux_signal_frames(true, true, true);
    expected_delay_result = -11;
    threads[0].signal_mask = child.signal_mask = mask;
    assert(call(101, 128, input, output, time, 8).action == thread_action::consumed);
    // Timeout already completed, before the next syscall. A late pending
    // signal must not replace the running RAX or write the old info buffer.
    monotonic_time += 200;
    info.signal = 42;
    expect_reply(call(100, 62, 1, 10), 0);
    assert(group->targets[9] == 101);
    ++event.token;
    assert(linux_signal_on_interrupt(1, event, ed::event_kind::running, copy_target).action ==
           thread_action::consumed);
    assert(info.signal == 42 && completion_values.back() == saved_rax && !child.delay.deadline);
    assert(group->pending == mask && !group->targets[9] && child.signal_mask == mask);
    expect_reply(call(100, 128, input, output, time, 8), 10);
    assert(info.signal == 10 && !group->pending);
    std::puts("MWH_THREAD_HOST sigwait_timeout_wins_preserves_running_state_and_late_signal PASS");
}
static void signal_wait_shared_routing() {
    using namespace xos::mwh;
    u64 mask = signal_bit(10);
    const auto input = reinterpret_cast<u64>(&mask);
    signal_action ignore{1, 0, 0, 0};
    linux_timespec zero{};
    const auto poll = reinterpret_cast<u64>(&zero);
    ed::event event{};
    event.binding = 1; event.token = 401;
    for (const bool leader_waits : {true, false}) {
        reset();
        configure_linux_signal_frames(true, true, true);
        expected_delay_result = -11;
        expect_reply(call(100, 13, 10, reinterpret_cast<u64>(&ignore), 0, 8), 0);
        auto& waiter = threads[leader_waits ? 0 : 1];
        const u64 sender = leader_waits ? 101 : 100;
        waiter.signal_mask = mask;
        event.target_tid = waiter.native_tid;
        linux_signal_info info{};
        const auto output = reinterpret_cast<u64>(&info);
        assert(call(waiter.native_tid, 128, input, output, 0, 8).action == thread_action::consumed);
        // kill(pid) checks the addressed leader's original mask even when
        // another thread has the opposite mask and a waiter is parked.
        expect_reply(call(sender, 62, 1, 10), 0);
        if (leader_waits) {
            assert(group->pending == mask && group->targets[9] == waiter.native_tid);
        } else {
            assert(!group->pending && !group->targets[9] && interrupted_tids.empty());
            // A directed send still reaches the blocked child.
            expect_reply(call(sender, 234, 1, waiter.tid, 10), 0);
        }
        assert(interrupted_tids.size() == 1 && interrupted_tids.back() == waiter.native_tid);
        assert(linux_signal_on_interrupt(1, event, ed::event_kind::deadline_wait, copy_target).action ==
               thread_action::consumed);
        assert(completion_values.size() == 1 && completion_values.back() == 10);
        assert(info.signal == 10 && info.code == (leader_waits ? 0 : -6) && info.sender_pid == 1);
        assert(waiter.signal_mask == mask && !waiter.signal_depth && !waiter.delay.deadline);
        assert(!waiter.pending_signals && !group->pending && !group->targets[9]);
        expect_reply(call(waiter.native_tid, 128, input, 0, poll, 8), -11);
    }
    std::puts("MWH_THREAD_HOST sigwait_ignored_process_signal_mixed_masks PASS");

    reset();
    configure_linux_signal_frames(true, true, true);
    expected_delay_result = -11;
    threads[0].signal_mask = threads[1].signal_mask = mask;
    linux_timespec timeout{0, 100};
    linux_signal_info old_info{}, fresh_info{};
    old_info.signal = 42;
    const auto before = old_info;
    assert(call(101, 128, input, reinterpret_cast<u64>(&old_info), reinterpret_cast<u64>(&timeout), 8).action ==
           thread_action::consumed);
    monotonic_time += 200;
    expect_reply(call(100, 62, 1, 10), 0);
    assert(group->targets[9] == 101 && interrupted_tids.size() == 1 && interrupted_tids.back() == 101);
    // The running capture is still outstanding. A zero-time poll may
    // dequeue the shared signal immediately after observing it pending.
    u64 pending = 0;
    expect_reply(call(100, 127, reinterpret_cast<u64>(&pending), 8), 0);
    assert(pending == mask);
    expect_reply(call(100, 128, input, reinterpret_cast<u64>(&fresh_info), poll, 8), 10);
    assert(fresh_info.signal == 10 && fresh_info.code == 0 && fresh_info.sender_pid == 1);
    assert(!group->pending && !group->targets[9]);
    event.target_tid = 101;
    ++event.token;
    assert(linux_signal_on_interrupt(1, event, ed::event_kind::running, copy_target).action ==
           thread_action::consumed);
    assert(completion_values.size() == 1 && completion_values.back() == saved_rax);
    assert(!std::memcmp(&old_info, &before, sizeof(old_info)) && !threads[1].delay.deadline);
    assert(threads[1].signal_mask == mask && !threads[1].signal_depth && !threads[1].pending_signals);
    expect_reply(call(100, 128, input, 0, poll, 8), -11);
    std::puts("MWH_THREAD_HOST sigwait_shared_poll_before_late_capture PASS");
}
static void start_io(xos::mwh::linux_descriptors& table, bool restart) {
    using namespace xos::mwh;
    reset();
    configure_linux_signal_frames(true, true, true);
    table.init([](u32) -> i64 { return -5; });
    configure_linux_descriptors(&table);
    signal_action action{0x40008000, signal_restorer | (restart ? signal_restart : 0), 0x40009000, 0};
    expect_reply(call(100, 13, 10, reinterpret_cast<u64>(&action), 0, 8), 0);
}
static void start_eventfd(xos::mwh::linux_descriptors& table, bool restart = true) {
    start_io(table, restart);
    assert(table.eventfd(0, 0) == 3);
}
static void park_eventfd(xos::mwh::linux_description* description, bool write, u64& word) {
    using namespace xos::mwh;
    captured.rax = write ? 1 : 0;
    captured.rdi = 3;
    captured.rsi = reinterpret_cast<u64>(&word);
    captured.rdx = sizeof(word);
    assert(call(101, captured.rax, 3, captured.rsi, sizeof(word)).action == thread_action::consumed);
    const auto& child = threads[1];
    assert(child.io.description == description && description->pins == 1 && child.io.write == write);
    assert(child.io.data == (write ? word : captured.rsi) && child.delay.deadline == ed::deadline_infinite);
    assert(delays.size() == 1 && delays.back() == ed::deadline_infinite);
}
static void capture_eventfd() {
    using namespace xos::mwh;
    static u64 token = 500;
    ed::event event{};
    event.binding = 1; event.token = ++token; event.target_tid = 101;
    assert(!interrupted_tids.empty() && interrupted_tids.back() == event.target_tid);
    interrupted_tids.clear();
    assert(linux_signal_on_interrupt(1, event, ed::event_kind::deadline_wait, copy_target).action ==
           thread_action::consumed);
}
static void return_from_io_handler() {
    using namespace xos::mwh;
    assert(threads[1].signal_depth == 1 && restored.instruction == 0x40008000);
    assert(!threads[1].io.description && !threads[1].delay.deadline && completion_values.empty());
    captured = restored;
    captured.stack += sizeof(u64);
    assert(call(101, 15).action == thread_action::consumed && !threads[1].signal_depth);
}
static void eventfd_signal_races() {
    using namespace xos::mwh;
    for (const bool signal_first : {false, true}) {
        linux_descriptors table{};
        start_eventfd(table);
        u64 data = 0, incoming = 17;
        park_eventfd(table.get(3), false, data);
        // An op25 wake and a signal can coalesce into one kind 3 event.
        if (signal_first) expect_reply(call(100, 234, 1, 2, 10), 0);
        expect_reply(call(100, 1, 3, reinterpret_cast<u64>(&incoming), 8), 8);
        if (!signal_first) expect_reply(call(100, 234, 1, 2, 10), 0);
        capture_eventfd();
        assert(data == incoming && !table.get(3)->counter && !table.get(3)->pins);
        return_from_io_handler();
        assert(restored.rax == 8 && restored.instruction == 0x40001002 && delays.size() == 1);
        assert(release_linux_io_waits() && table.close_all() == 0);
    }
    std::puts("MWH_THREAD_HOST eventfd_ready_and_signal_single_completion PASS");

    for (const bool restart : {false, true}) {
        linux_descriptors table{};
        start_eventfd(table, restart);
        auto* original = table.get(3);
        assert(original->counter_write(~u64{1}) == 8 && table.dup(3) == 4);
        u64 data = 7;
        park_eventfd(original, true, data);
        expect_reply(call(100, 234, 1, 2, 10), 0);
        capture_eventfd();
        assert(!original->pins && original->counter == ~u64{1});
        // A real handler can replace the FD and edit the input before sigreturn.
        assert(table.close(3) == 0 && table.eventfd(13, 0) == 3);
        data = 9;
        return_from_io_handler();
        assert(restored.rdi == 3 && restored.rsi == reinterpret_cast<u64>(&data) && restored.rdx == 8);
        if (restart) {
            assert(restored.rax == 1 && restored.instruction == 0x40001000);
            expect_reply(call(101, restored.rax, restored.rdi, restored.rsi, restored.rdx), 8);
        } else {
            assert(static_cast<i64>(restored.rax) == -4 && restored.instruction == 0x40001002);
        }
        assert(table.get(3)->counter == (restart ? 22u : 13u) && original->counter == ~u64{1});
        assert(release_linux_io_waits() && table.close_all() == 0);
    }
    std::puts("MWH_THREAD_HOST eventfd_writer_eintr_and_restart_with_reused_fd PASS");
}
static void eventfd_rearm_and_cleanup() {
    using namespace xos::mwh;
    for (const bool reject_retry : {false, true}) {
        linux_descriptors table{};
        start_eventfd(table);
        auto* original = table.get(3);
        assert(original->counter_write(~u64{1}) == 8 && table.dup(3) == 4);
        u64 data = 7, drained = 0;
        park_eventfd(original, true, data);
        expect_reply(call(100, 234, 1, 2, 10), 0);
        signal_action ignore{1, 0, 0, 0};
        expect_reply(call(100, 13, 10, reinterpret_cast<u64>(&ignore), 0, 8), 0);
        assert(table.close(3) == 0 && table.eventfd(13, 0) == 3 && table.fcntl(4, 4, 0x800) == 0);
        data = 9;
        reject_delay = reject_retry;
        capture_eventfd();
        if (!reject_retry) {
            // A discarded signal continues the same I/O using the original copy and pin.
            assert(completion_values.empty() && delays.size() == 2 && delays.back() == ed::deadline_infinite);
            assert(threads[1].io.description == original && threads[1].io.data == 7 && original->pins == 1);
            expect_reply(call(100, 0, 4, reinterpret_cast<u64>(&drained), 8), 8);
            assert(drained == ~u64{1});
            capture_eventfd();
        }
        assert(completion_values.size() == 1 && static_cast<i64>(completion_values.back()) == (reject_retry ? -11 : 8));
        assert(original->counter == (reject_retry ? ~u64{1} : 7) && table.get(3)->counter == 13);
        assert(!original->pins && !threads[1].io.description && !threads[1].delay.deadline && !threads[1].signal_depth);
        assert(release_linux_io_waits() && table.close_all() == 0);
    }
    std::puts("MWH_THREAD_HOST eventfd_discard_rearm_original_pin_and_failure PASS");

    linux_descriptors table{};
    start_eventfd(table);
    auto* original = table.get(3);
    u64 data = 42;
    reject_delay = true;
    expect_reply(call(101, 0, 3, reinterpret_cast<u64>(&data), 8), -11);
    assert(!original->pins && !threads[1].io.description && !threads[1].delay.deadline);
    reject_delay = false;
    park_eventfd(original, false, data);
    assert(call(100, 0, 3, reinterpret_cast<u64>(&data), 8).action == thread_action::consumed);
    assert(table.close_all() == 0 && original->pins == 2 && original->references == 2);
    assert(release_linux_io_waits() && !threads[0].io.description && !threads[1].io.description);
    assert(data == 42 && completion_values.empty());
    for (u32 fd = 0; fd < linux_descriptors::limit; ++fd) assert(table.eventfd(0, 0) == fd);
    assert(table.close_all() == 0);
    std::puts("MWH_THREAD_HOST eventfd_failed_park_and_instance_exit_release PASS");
}
struct host_poll_fd { i32 fd; u16 events, revents; };
static_assert(sizeof(host_poll_fd) == 8 && __builtin_offsetof(host_poll_fd, revents) == 6);
static void capture_poll(u64 tid, ed::event_kind kind = ed::event_kind::deadline_wait) {
    using namespace xos::mwh;
    // The native backend merges repeated requests for the same target.
    bool requested = false;
    for (auto& recipient : interrupted_tids) {
        if (recipient != tid) continue;
        recipient = 0;
        requested = true;
    }
    assert(requested);
    static u64 token = 600;
    ed::event event{};
    event.binding = 1; event.token = ++token; event.target_tid = tid;
    assert(linux_signal_on_interrupt(1, event, kind, copy_target).action == thread_action::consumed);
}
static void poll_immediate() {
    using namespace xos::mwh;
    reset();
    configure_linux_signal_frames(true, true, true);
    linux_descriptors table{};
    table.init([](u32 handle) -> i64 { return handle == 41 ? 0 : -5; });
    configure_linux_descriptors(&table);
    assert(table.eventfd(0, 0) == 3 && table.open(41, 0, 0) == 4);
    expect_reply(call(101, 7, 1, 0, 0), 0);
    expect_reply(call(101, 7, 1, 257, 0), -22);
    expect_reply(call(101, 7, 1, 1, 0), -14);
    expect_reply(call(101, 7, ~u64{3}, 1, 0), -14);
    host_poll_fd set[] = {{-1, 0xffff, 9}, {256, 0, 9}, {0, 0, 9}, {1, 0x145, 9},
                         {3, 1, 9}, {3, 5, 9}, {4, 0x145, 9}};
    const u16 expected[] = {0, 0x20, 8, 0x104, 0, 4, 0x145};
    expect_reply(call(101, 7, reinterpret_cast<u64>(set), 7, 0), 5);
    for (u32 i = 0; i < 7; ++i) assert(set[i].revents == expected[i]);
    host_poll_fd full[256]{};
    for (auto& row : full) row = {1, 4, 0};
    expect_reply(call(101, 7, reinterpret_cast<u64>(full), 256, ~u64{0}), 256);
    for (const auto& row : full) assert(row.revents == 4);

    // Permit the input copy but fail the exact two-byte output field.
    static host_poll_fd guarded{1, 4, 9};
    ed::event event{};
    event.binding = 1; event.token = 599; event.target_tid = 101; event.number = 7;
    event.arguments[0] = reinterpret_cast<u64>(&guarded); event.arguments[1] = 1;
    auto read_only = [](u64 address, void* buffer, u64 length, bool write) -> i64 {
        if (!write) return copy_target(address, buffer, length, false);
        assert(address == reinterpret_cast<u64>(&guarded.revents) && length == sizeof(u16));
        return -3;
    };
    expect_reply(linux_thread_call(1, event, read_only), -14);
    assert(guarded.revents == 9 && delays.empty());
    assert(release_linux_io_waits() && table.close_all() == 0);
    std::puts("MWH_THREAD_HOST poll_immediate_masks_limits_and_output_fault PASS");
}
static void poll_competing_waiters() {
    using namespace xos::mwh;
    linux_descriptors table{};
    start_eventfd(table);
    expect_reply(call(100, 56, required_clone_flags, 0x2000), 3);
    host_poll_fd first{3, 1, 9}, second{3, 1, 9};
    assert(call(101, 7, reinterpret_cast<u64>(&first), 1, 25).action == thread_action::consumed);
    assert(call(102, 7, reinterpret_cast<u64>(&second), 1, 75).action == thread_action::consumed);
    assert(delays.size() == 2 && delays[0] == 1025000000 && delays[1] == 1075000000);
    assert(!first.revents && !second.revents);
    u64 data = 9, drained = 0;
    monotonic_time += 10000000;
    expect_reply(call(100, 1, 3, reinterpret_cast<u64>(&data), 8), 8);
    capture_poll(101);
    assert(first.revents == 1 && completion_values.size() == 1 && completion_values.back() == 1);
    // The first observer consumes readiness before the second capture is received.
    expect_reply(call(101, 0, 3, reinterpret_cast<u64>(&drained), 8), 8);
    assert(drained == data);
    capture_poll(102);
    assert(!second.revents && completion_values.size() == 1);
    assert(delays.size() == 3 && delays.back() == delays[1]);
    interrupted_tids.clear();
    expect_reply(call(100, 1, 3, reinterpret_cast<u64>(&data), 8), 8);
    capture_poll(102);
    assert(second.revents == 1 && completion_values.size() == 2 && completion_values.back() == 1);
    assert(release_linux_io_waits() && table.close_all() == 0);
    std::puts("MWH_THREAD_HOST poll_competing_waiters_rearm_original_deadline PASS");
}
static void poll_interruption() {
    using namespace xos::mwh;
    for (const bool ready : {false, true}) {
        linux_descriptors table{};
        start_eventfd(table, true); // SA_RESTART
        host_poll_fd row{3, 1, 0};
        captured.rax = 7; captured.rdi = reinterpret_cast<u64>(&row);
        captured.rsi = 1; captured.rdx = ~u64{0};
        assert(call(101, 7, captured.rdi, 1, captured.rdx).action == thread_action::consumed);
        assert(delays.size() == 1 && delays.back() == ed::deadline_infinite);
        expect_reply(call(100, 234, 1, 2, 10), 0);
        u64 value = 1;
        if (ready) expect_reply(call(100, 1, 3, reinterpret_cast<u64>(&value), 8), 8);
        capture_poll(101);
        assert(restored.instruction == 0x40008000 && completion_values.empty());
        captured = restored;
        captured.stack += sizeof(u64);
        assert(call(101, 15).action == thread_action::consumed);
        assert(restored.instruction == 0x40001002 && static_cast<i64>(restored.rax) == (ready ? 1 : -4));
        assert(row.revents == (ready ? 1 : 0) && delays.size() == 1);
        assert(release_linux_io_waits() && table.close_all() == 0);
    }
    std::puts("MWH_THREAD_HOST poll_readiness_wins_and_signal_never_restarts PASS");
}
static void poll_timeout_and_reuse() {
    using namespace xos::mwh;
    linux_descriptors table{};
    start_eventfd(table);
    host_poll_fd row{3, 1, 9};
    const auto address = reinterpret_cast<u64>(&row);
    assert(call(101, 7, address, 1, 5).action == thread_action::consumed);
    assert(delays.size() == 1 && delays.back() == 1005000000 && !row.revents);
    monotonic_time += 6000000;
    // A native timeout returned zero. The old pollfd storage now belongs to the caller.
    row.revents = 42;
    captured.rax = saved_rax;
    u64 data = 1;
    expect_reply(call(100, 1, 3, reinterpret_cast<u64>(&data), 8), 8);
    capture_poll(101, ed::event_kind::running);
    assert(row.revents == 42 && completion_values.size() == 1 && completion_values.back() == saved_rax);
    interrupted_tids.clear();
    assert(notify_linux_pollers(1) && interrupted_tids.empty());
    expect_reply(call(101, 7, address, 1, 0), 1);
    assert(row.revents == 1);
    assert(release_linux_io_waits() && table.close_all() == 0);
    std::puts("MWH_THREAD_HOST poll_timeout_running_capture_preserves_user_storage PASS");

    for (const bool same_object : {false, true}) {
        linux_descriptors replacement{};
        start_eventfd(replacement);
        assert(replacement.dup(3) == 4);
        row = {3, 1, 0};
        assert(call(101, 7, address, 1, 100).action == thread_action::consumed);
        // Only revents is output. The copied request still watches the old generation.
        row.fd = -1; row.events = 4;
        assert(replacement.close(3) == 0 && notify_linux_pollers(1));
        if (same_object) assert(replacement.dup2(4, 3) == 3);
        else assert(replacement.eventfd(11, 0) == 3);
        assert(notify_linux_pollers(1));
        capture_poll(101);
        assert(completion_values.size() == 1 && completion_values.back() == 1);
        assert(row.fd == -1 && row.events == 4 && row.revents == 0x20);
        assert(release_linux_io_waits() && replacement.close_all() == 0);
    }
    std::puts("MWH_THREAD_HOST poll_reused_generation_only_writes_revents PASS");
}
struct host_epoll_event { u32 events, low, high; };
static_assert(sizeof(host_epoll_event) == 12);
// Each table contains 64 full-duplex packet buffers. Keep the fixtures off
// the test stack when the sanitizer compiler inlines several scenarios.
struct host_descriptors {
    std::unique_ptr<xos::mwh::linux_descriptors> owner = std::make_unique<xos::mwh::linux_descriptors>();
    xos::mwh::linux_descriptors& table = *owner;
};
struct pwait_scenario : host_descriptors {
    host_poll_fd row{3, 1, 77};
    host_epoll_event output{};
    xos::mwh::linux_timespec timeout{0, 250000123};
    u64 mask = xos::mwh::signal_bit(12) | xos::mwh::unblockable_signals;
    pwait_scenario() {
        start_eventfd(table); // Handler for SIGUSR1 has SA_RESTART.
        expect_reply(call(100, 291), 4);
        host_epoll_event watch{1, 23, 41};
        expect_reply(call(100, 233, 4, 1, 3, reinterpret_cast<u64>(&watch)), 0);
    }
    ~pwait_scenario() { assert(xos::mwh::release_linux_io_waits() && !table.close_all()); }
    xos::mwh::thread_result wait(u64 nr, u64 tid = 101, u64 size = 8) {
        const auto time = reinterpret_cast<u64>(&timeout), set = reinterpret_cast<u64>(&mask);
        if (nr == 271) return call(tid, nr, reinterpret_cast<u64>(&row), 1, time, set, size);
        return call(tid, nr, 4, reinterpret_cast<u64>(&output), 1, nr == 281 ? 250 : time, set, size);
    }
    u64 next() const {
        u64 deadline = ed::deadline_infinite;
        assert(xos::mwh::service_linux_deadlines(1, deadline));
        return deadline;
    }
};

static void pwait_validation() {
    using namespace xos::mwh;
    pwait_scenario s;
    auto& child = threads[1];
    const auto original = child.signal_mask = signal_bit(15);
    for (const u64 nr : {271u, 281u, 441u}) {
        expect_reply(s.wait(nr, 101, 16), -22);
        reject_delay = true;
        expect_reply(s.wait(nr), -11);
        reject_delay = false;
        assert(child.signal_mask == original && !s.table.get(4)->pins && delays.empty());
    }
    expect_reply(call(101, 271, 0, 0, 1), -14);
    expect_reply(call(101, 271, 0, 0, 0, 1, 8), -14);
    expect_reply(call(101, 441, 4, reinterpret_cast<u64>(&s.output), 1, 1, 0, 8), -14);
    s.timeout = {0, 1000000000};
    expect_reply(s.wait(271), -22);
    expect_reply(s.wait(441), -22);
    s.timeout = {18446744073, 709551615};
    expect_reply(s.wait(271), -22);
    expect_reply(s.wait(441), -22);
    s.timeout = {0, 0};
    expect_reply(call(101, 271, 0, 0, reinterpret_cast<u64>(&s.timeout), 0, 1), 0);
    const auto set = reinterpret_cast<u64>(&s.mask);
    child.signal_depth = signal_depth_limit;
    expect_reply(call(101, 271, 0, 0, 0, set, 8), -11);
    expect_reply(call(101, 281, 4, reinterpret_cast<u64>(&s.output), 1, ~u64{0}, set, 8), -11);
    expect_reply(s.wait(441), 0);
    s.row.events = 4;
    expect_reply(call(101, 271, reinterpret_cast<u64>(&s.row), 1, 0, set, 8), 1);
    child.signal_depth = 0;
    assert(child.signal_mask == original && s.next() == ed::deadline_infinite && delays.empty());

    // Linux raw ppoll attempts to update the timeout even on early readiness.
    // A read-only timeout does not change the successful poll result.
    static u64 readonly, attempts;
    readonly = reinterpret_cast<u64>(&s.timeout);
    attempts = 0;
    auto copy = [](u64 address, void* bytes, u64 length, bool write) -> i64 {
        if (write && address == readonly) { ++attempts; return -3; }
        return copy_target(address, bytes, length, write);
    };
    s.timeout = {1, 17};
    ed::event event{};
    event.binding = 1; event.target_tid = 101; event.token = 906; event.number = 271;
    event.arguments[0] = reinterpret_cast<u64>(&s.row);
    event.arguments[1] = 1;
    event.arguments[2] = readonly;
    expect_reply(linux_thread_call(1, event, copy), 1);
    assert(s.row.revents == 4 && attempts == 1 && s.timeout.seconds == 1 && s.timeout.nanoseconds == 17);
    std::puts("MWH_THREAD_HOST pwait_shape_park_rollback_and_readonly_ppoll PASS");
}

static void pwait_signal_frames() {
    using namespace xos::mwh;
    for (const u64 nr : {271u, 281u, 441u}) {
        pwait_scenario s;
        auto& child = threads[1];
        const auto original = child.signal_mask = signal_bit(10) | signal_bit(15);
        captured.rax = nr;
        if (nr == 281) {
            // A directed signal pending before the temporary unblock must
            // claim the syscall without first publishing a native wait.
            expect_reply(call(100, 234, 1, 2, 10), 0);
            const auto result = s.wait(nr);
            if (result.action == thread_action::reply) {
                expect_reply(result, -4);
                ed::event event{};
                event.binding = 1; event.target_tid = 101; event.token = 102; event.number = nr;
                assert(linux_signal_on_reply(1, event, copy_target, result.value).action == thread_action::consumed);
            } else assert(result.action == thread_action::consumed);
            assert(delays.empty());
        } else {
            assert(s.wait(nr).action == thread_action::consumed);
            assert(delays.size() == 1 && delays.back() == ed::deadline_infinite && s.next() == 1250000123);
            assert(child.signal_mask == signal_bit(12));
            s.mask = original; // The active mask is a snapshot.
            monotonic_time += 125000000;
            expect_reply(call(100, 234, 1, 2, 10), 0);
            capture_poll(101);
            assert(!s.timeout.seconds && s.timeout.nanoseconds == (nr == 271 ? 125000123 : 250000123));
        }
        assert(child.signal_mask == (signal_bit(12) | signal_bit(10)) && restored.rdi == 10);
        assert(!s.table.get(4)->pins && s.next() == ed::deadline_infinite);
        // Linux x86-64 ucontext in RDX, with uc_sigmask at byte 296.
        u64 saved = 0;
        assert(copy_target(restored.rdx + 296, &saved, 8, false) == 8 && saved == original);
        if (nr == 441) {
            saved |= signal_bit(14);
            assert(copy_target(restored.rdx + 296, &saved, 8, true) == 8);
        }
        return_from_io_handler();
        assert(child.signal_mask == saved && static_cast<i64>(restored.rax) == -4 && restored.instruction == 0x40001002);
    }
    std::puts("MWH_THREAD_HOST pwait_pending_and_parked_eintr_handler_and_editable_mask PASS");
}

static void pwait_capture_priority() {
    using namespace xos::mwh;
    for (const bool ready : {false, true}) {
        pwait_scenario s;
        auto& child = threads[1];
        const auto original = child.signal_mask = signal_bit(10);
        assert(s.wait(271).action == thread_action::consumed && s.next() == 1250000123);
        expect_reply(call(100, 234, 1, 2, 10), 0);
        s.timeout = {7, 1};
        monotonic_time = 1250000123;
        if (ready) {
            u64 one = 1;
            expect_reply(call(100, 1, 3, reinterpret_cast<u64>(&one), 8), 8);
        }
        // Both the signal request and expiry can converge on one capture.
        s.next();
        capture_poll(101);
        assert(completion_values.size() == 1 && completion_values.back() == (ready ? 1u : 0u));
        assert(s.row.revents == (ready ? 1 : 0) && !s.timeout.seconds && !s.timeout.nanoseconds);
        assert(child.signal_mask == original && child.pending_signals == original && !child.signal_depth);
        assert(s.next() == ed::deadline_infinite && delays.size() == 1);
    }
    // Reverse the mask. A pending signal blocked only by epoll_pwait2
    // becomes deliverable when readiness restores the original mask.
    pwait_scenario s;
    const auto original = threads[1].signal_mask = signal_bit(15);
    s.mask |= signal_bit(10);
    captured.rax = 441;
    assert(s.wait(441).action == thread_action::consumed);
    expect_reply(call(100, 234, 1, 2, 10), 0);
    assert(interrupted_tids.empty());
    u64 one = 1;
    expect_reply(call(100, 1, 3, reinterpret_cast<u64>(&one), 8), 8);
    capture_poll(101);
    assert(s.output.events == 1 && s.output.low == 23 && s.output.high == 41);
    assert(threads[1].signal_mask == (original | signal_bit(10)) && !s.table.get(4)->pins);
    return_from_io_handler();
    assert(restored.rax == 1 && threads[1].signal_mask == original && !threads[1].pending_signals);
    std::puts("MWH_THREAD_HOST pwait_ready_before_timeout_before_signal_restores_original_mask PASS");
}

static void pwait_deadline_order() {
    using namespace xos::mwh;
    pwait_scenario s;
    auto* queue = s.table.get(4);
    const auto original = threads[1].signal_mask = signal_bit(15);
    expect_reply(call(100, 56, required_clone_flags, 0x2000), 3);
    assert(s.wait(281).action == thread_action::consumed && queue->pins == 1 && s.next() == 1250000000);
    // Even an unmasked ppoll needs the broker to write back its raw timeout.
    s.timeout = {0, 125000123};
    assert(call(102, 271, 0, 0, reinterpret_cast<u64>(&s.timeout)).action == thread_action::consumed);
    assert(s.next() == 1125000123 && delays.size() == 2 && delays[0] == ed::deadline_infinite &&
           delays[1] == ed::deadline_infinite);
    monotonic_time += 75000000;
    expect_reply(call(100, 234, 1, 2, 10), 0);
    signal_action ignore{1, 0, 0, 0};
    expect_reply(call(100, 13, 10, reinterpret_cast<u64>(&ignore), 0, 8), 0);
    s.mask = 0;
    capture_poll(101);
    assert(delays.size() == 3 && delays.back() == ed::deadline_infinite && completion_values.empty());
    assert(threads[1].signal_mask == signal_bit(12) && queue->pins == 1);
    interrupted_tids.clear();
    assert(!s.table.close(4) && s.table.epoll(0) == 4 && notify_linux_pollers(1));
    monotonic_time = 1125000122;
    assert(s.next() == 1125000123 && interrupted_tids.empty());
    ++monotonic_time;
    s.next();
    s.next();
    assert(interrupted_tids.size() == 1 && interrupted_tids.back() == 102);
    capture_poll(102);
    assert(!s.timeout.seconds && !s.timeout.nanoseconds && s.next() == 1250000000);
    monotonic_time = 1250000000;
    s.next();
    capture_poll(101);
    assert(!queue->references && !s.table.get(4)->pins && threads[1].signal_mask == original);
    assert(completion_values.size() == 2 && !completion_values[0] && !completion_values[1]);
    assert(s.next() == ed::deadline_infinite);
    std::puts("MWH_THREAD_HOST pwait_discard_rearm_next_deadline_and_closed_queue_release PASS");
}

static void epoll_wait_lifetime() {
    using namespace xos::mwh;
    linux_descriptors table{};
    start_eventfd(table);
    expect_reply(call(100, 291, 0), 4);
    expect_reply(call(100, 56, required_clone_flags, 0x2000), 3);
    host_epoll_event interest{0x40000001, 7, 91}, first{}, second{};
    const auto address = reinterpret_cast<u64>(&interest);
    expect_reply(call(101, 281, 4, reinterpret_cast<u64>(&first), 1, 0, 1, 8), -14);
    assert(call(101, 232, 4, reinterpret_cast<u64>(&first), 1, 125).action == thread_action::consumed);
    assert(call(102, 232, 4, reinterpret_cast<u64>(&second), 1, 250).action == thread_action::consumed);
    auto* queue = table.get(4);
    assert(queue->pins == 2);
    u64 value = 23;
    expect_reply(call(100, 1, 3, reinterpret_cast<u64>(&value), 8), 8);
    assert(interrupted_tids.empty());
    // ADD to an empty sleeping queue. Only one waiter gets the one-shot.
    expect_reply(call(100, 233, 4, 1, 3, address), 0);
    capture_poll(101);
    assert(first.events == 1 && first.low == 7 && first.high == 91 && queue->pins == 1);
    capture_poll(102);
    assert(!second.events && delays.size() == 3 && delays[1] == delays.back());
    // A second notification after MOD belongs to the pinned queue even if
    // its descriptor number is recycled before we receive the capture.
    interest.high = 92;
    expect_reply(call(100, 233, 4, 3, 3, address), 0);
    assert(table.close(4) == 0 && table.epoll(0) == 4 && table.get(4) != queue);
    capture_poll(102);
    assert(second.high == 92 && !queue->references);
    assert(completion_values.size() == 2 && completion_values[0] == 1 && completion_values[1] == 1);
    expect_reply(call(100, 281, 4, reinterpret_cast<u64>(&first), 1, 0, 0, 8), 0);
    assert(release_linux_io_waits() && table.close_all() == 0);
    std::puts("MWH_THREAD_HOST epoll_ctl_wakes_and_oneshot_waiters_keep_queue_identity PASS");
}
static void epoll_timeout_and_delivery() {
    using namespace xos::mwh;
    for (const bool expired : {true, false}) {
        linux_descriptors table{};
        start_eventfd(table);
        expect_reply(call(100, 213, 1), 4);
        host_epoll_event interest{0x80000001, 13, 15}, output{};
        expect_reply(call(100, 233, 4, 1, 3, reinterpret_cast<u64>(&interest)), 0);
        const auto address = reinterpret_cast<u64>(&output);
        captured.rax = 232; captured.rdi = 4; captured.rsi = address; captured.rdx = 1;
        assert(call(101, 232, 4, address, 1, 20).action == thread_action::consumed);
        if (expired) {
            monotonic_time += 30000000;
            output.high = 78;
            captured.rax = saved_rax;
            u64 value = 9;
            expect_reply(call(100, 1, 3, reinterpret_cast<u64>(&value), 8), 8);
            capture_poll(101, ed::event_kind::running);
            assert(output.high == 78 && completion_values.back() == saved_rax);
            expect_reply(call(101, 232, 4, address, 1, 0), 1);
            assert(output.events == 1 && output.high == 15);
        } else {
            expect_reply(call(100, 234, 1, 2, 10), 0);
            capture_poll(101);
            assert(restored.instruction == 0x40008000 && !output.events);
            captured = restored;
            captured.stack += sizeof(u64);
            assert(call(101, 15).action == thread_action::consumed);
            assert(restored.instruction == 0x40001002 && static_cast<i64>(restored.rax) == -4);
        }
        assert(!table.get(4)->pins);
        assert(release_linux_io_waits() && table.close_all() == 0);
    }
    std::puts("MWH_THREAD_HOST epoll_expired_capture_keeps_edge_and_signal_returns_eintr PASS");
    linux_descriptors table{};
    start_eventfd(table);
    expect_reply(call(100, 291), 4);
    host_epoll_event output{0, 0, 56};
    auto* queue = table.get(4);
    assert(call(101, 232, 4, reinterpret_cast<u64>(&output), 1, 20).action == thread_action::consumed);
    monotonic_time += 30000000;
    assert(table.close(4) == 0 && notify_linux_pollers(1) && queue->pins == 1);
    capture_poll(101, ed::event_kind::running);
    assert(!queue->references && output.high == 56 && completion_values.back() == saved_rax);
    assert(release_linux_io_waits() && table.close_all() == 0);
    std::puts("MWH_THREAD_HOST epoll_closed_queue_retired_by_running_capture PASS");
}
struct socket_scenario : host_descriptors {
    explicit socket_scenario(bool restart = true, u32 type = 1) {
        start_io(table, restart);
        pair(3, 4, type);
    }
    ~socket_scenario() { assert(xos::mwh::release_linux_io_waits() && !table.close_all()); }
    void pair(u32 first, u32 second, u32 type = 1) {
        u32 fds[2]{};
        expect_reply(call(100, 53, 1, type, 0, reinterpret_cast<u64>(&fds)), 0);
        assert(fds[0] == first && fds[1] == second);
    }
    void park(u64 number, u64 address, u64 count, u64 flags = 0) {
        captured.rax = number; captured.rdi = 3; captured.rsi = address;
        captured.rdx = count; captured.r10 = flags;
        const auto previous = delays.size();
        assert(call(101, number, 3, address, count, flags).action == xos::mwh::thread_action::consumed);
        assert(delays.size() == previous + 1 && delays.back() == ed::deadline_infinite && table.get(3)->pins == 1);
    }
};

static void socket_wait_identity() {
    using namespace xos::mwh;
    socket_scenario s;
    auto& t = s.table;
    u8 byte = 0, incoming = 19;
    const auto input = reinterpret_cast<u64>(&incoming), output = reinterpret_cast<u64>(&byte);
    auto* original = t.get(3);
    assert(t.dup(3) == 5);
    expect_reply(call(101, 45, 3, output, 1, 0x40), -11);
    assert(!original->pins && delays.empty());
    s.park(45, output, 1, 2); // MSG_PEEK
    assert(!t.close(3) && notify_linux_pollers(1));
    s.pair(3, 6);
    expect_reply(call(100, 44, 6, input, 1), 1);
    assert(interrupted_tids.empty() && original->pins == 1);
    incoming = 42;
    expect_reply(call(100, 1, 4, input, 1), 1);
    capture_poll(101);
    assert(completion_values.size() == 1 && completion_values.back() == 1 && !original->pins && byte == 42);
    byte = 0;
    expect_reply(call(101, 0, 5, output, 1), 1);
    assert(byte == 42);
    expect_reply(call(101, 0, 3, output, 1), 1);
    assert(byte == 19);
    s.park(0, output, 1);
    assert(!t.close(6) && notify_linux_pollers(1));
    capture_poll(101);
    assert(completion_values.size() == 2 && !completion_values.back() && byte == 19 && !t.get(3)->pins);
    std::puts("MWH_THREAD_HOST socket_peek_pin_reused_fd_and_close_eof PASS");
}

static void socket_backpressure() {
    using namespace xos::mwh;
    for (const bool shutdown : {false, true}) {
        socket_scenario s;
        u8 bytes[2048]{}, incoming[2]{7, 8};
        const auto buffer = reinterpret_cast<u64>(bytes), input = reinterpret_cast<u64>(incoming);
        expect_reply(call(100, 1, 3, buffer, sizeof(bytes)), 2048);
        expect_reply(call(101, 44, 3, input, 2, 0x40), -11);
        s.park(44, input, 2, 0x4000); // MSG_NOSIGNAL survives the blocked send.
        if (shutdown) expect_reply(call(100, 48, 4, 0), 0);
        else expect_reply(call(100, 0, 4, buffer, 1), 1);
        capture_poll(101);
        assert(completion_values.size() == 1 && static_cast<i64>(completion_values.back()) == (shutdown ? -32 : 1));
        assert(!s.table.get(3)->pins && !threads[1].pending_signals);
        expect_reply(call(100, 0, 4, buffer, sizeof(bytes)), 2048);
        assert(bytes[2047] == (shutdown ? 0 : 7));
    }
    std::puts("MWH_THREAD_HOST socket_blocked_writer_short_wake_and_shutdown_epipe PASS");
}

static void socket_signal_races() {
    using namespace xos::mwh;
    for (const bool restart : {false, true}) {
        socket_scenario s(restart);
        u8 byte = 0, incoming = 91;
        const auto output = reinterpret_cast<u64>(&byte);
        s.park(45, output, 1, 2);
        expect_reply(call(100, 234, 1, 2, 10), 0);
        capture_poll(101);
        assert(!s.table.get(3)->pins && !byte);
        // A restarted recvfrom resolves the FD afresh and retains MSG_PEEK in R10.
        assert(!s.table.close(3) && notify_linux_pollers(1));
        s.pair(3, 5);
        expect_reply(call(100, 1, 5, reinterpret_cast<u64>(&incoming), 1), 1);
        return_from_io_handler();
        if (restart) {
            assert(restored.instruction == 0x40001000 && restored.rax == 45 && restored.r10 == 2);
            expect_reply(call(101, restored.rax, restored.rdi, restored.rsi, restored.rdx, restored.r10), 1);
            assert(byte == 91);
        } else {
            assert(restored.instruction == 0x40001002 && static_cast<i64>(restored.rax) == -4 && !byte);
        }
        byte = 0;
        expect_reply(call(101, 0, 3, output, 1), 1);
        assert(byte == 91);
    }
    std::puts("MWH_THREAD_HOST socket_recvfrom_eintr_restart_peek_and_reuse PASS");

    socket_scenario s;
    u8 byte = 87;
    s.park(0, reinterpret_cast<u64>(&byte), 1);
    expect_reply(call(100, 234, 1, 2, 10), 0);
    expect_reply(call(100, 48, 4, 1), 0);
    capture_poll(101);
    return_from_io_handler();
    assert(restored.instruction == 0x40001002 && !restored.rax && byte == 87);
    assert(!s.table.get(3)->pins && delays.size() == 1);
    std::puts("MWH_THREAD_HOST socket_eof_wins_coalesced_signal_without_restart PASS");
}

static void socket_sigpipe() {
    using namespace xos::mwh;
    for (const bool blocked : {false, true}) {
        socket_scenario s;
        signal_action handler{0x40008000, signal_restorer | signal_restart, 0x40009000, 0};
        expect_reply(call(100, 13, 13, reinterpret_cast<u64>(&handler), 0, 8), 0);
        expect_reply(call(100, 48, 4, 0), 0);
        u64 mask = signal_bit(13), pending = 0;
        const auto input = reinterpret_cast<u64>(&mask), output = reinterpret_cast<u64>(&pending);
        if (blocked) expect_reply(call(101, 14, 0, input, 0, 8), 0);
        ed::event event{};
        event.binding = 1; event.token = 820; event.target_tid = 101;
        auto trap = [&](u64 number, u64 fd, u64 count, u64 flags, i64 expected) {
            ++event.token;
            event.number = captured.rax = number;
            event.arguments[0] = captured.rdi = fd;
            event.arguments[1] = captured.rsi = input;
            event.arguments[2] = captured.rdx = count;
            event.arguments[3] = captured.r10 = flags;
            const auto result = linux_thread_call(1, event, copy_target);
            expect_reply(result, expected);
            return linux_signal_on_reply(1, event, copy_target, result.value).action;
        };
        assert(trap(44, 3, 1, 0x4000, -32) == thread_action::unhandled);
        assert(!threads[1].pending_signals);
        const auto action = trap(1, 3, 1, 0, -32);
        if (blocked) {
            assert(action == thread_action::unhandled);
            expect_reply(call(101, 127, output, 8), 0);
            assert(pending == mask && !threads[0].pending_signals && !group->pending);
            assert(trap(14, 1, 0, 8, 0) == thread_action::consumed);
        } else {
            assert(action == thread_action::consumed);
        }
        assert(restored.rdi == 13 && !threads[1].pending_signals);
        return_from_io_handler();
        assert(restored.instruction == 0x40001002 && static_cast<i64>(restored.rax) == (blocked ? 0 : -32));
    }
    std::puts("MWH_THREAD_HOST socket_sigpipe_nosignal_thread_mask_and_delivery PASS");
}

static void socket_terminated_waiter() {
    using namespace xos::mwh;
    socket_scenario s;
    expect_reply(call(100, 56, required_clone_flags, 0x2000), 3);
    u8 a = 37, b = 58;
    auto* held = s.table.get(3);
    auto* peer = s.table.get(4);
    s.park(0, reinterpret_cast<u64>(&a), 1);
    assert(call(102, 0, 4, reinterpret_cast<u64>(&b), 1).action == thread_action::consumed);
    assert(!s.table.close(3) && notify_linux_pollers(1));
    assert(held->references == 1 && peer->pins == 1 && interrupted_tids.empty());
    expect_reply(call(100, 234, 1, 2, 15), 0); // Default SIGTERM disposition.
    assert(interrupted_tids.size() == 1 && interrupted_tids.back() == 101);
    interrupted_tids.clear();
    ed::event event{};
    event.binding = 1; event.token = 865; event.target_tid = 101;
    const auto result = linux_signal_on_interrupt(1, event, ed::event_kind::deadline_wait, copy_target);
    // Dropping the final reference makes B readable, but complete_exit has
    // already retired the binding. Even a failed op25 would be a stale request.
    assert(retired_binding == 1 && completion_values.size() == 1 && completion_values.back() == 143);
    assert(interrupted_tids.empty() && result.action == thread_action::consumed);
    assert(!held->references && (peer->socket_ready() & 1));
    assert(release_linux_io_waits() && !peer->pins && interrupted_tids.empty() && a == 37 && b == 58);
    std::puts("MWH_THREAD_HOST socket_termination_last_pin_skips_retired_binding PASS");
}
static void socket_rearm_and_exit() {
    using namespace xos::mwh;
    socket_scenario s;
    auto& t = s.table;
    u8 byte = 31, other = 17;
    const auto output = reinterpret_cast<u64>(&byte), input = reinterpret_cast<u64>(&other);
    reject_delay = true;
    expect_reply(call(101, 0, 3, output, 1), -11);
    assert(!t.get(3)->pins && delays.empty());
    reject_delay = false;
    s.park(0, output, 1);
    expect_reply(call(100, 1, 4, input, 1), 1);
    expect_reply(call(100, 0, 3, input, 1), 1); // Another reader wins the byte.
    capture_poll(101);
    assert(delays.size() == 2 && delays.back() == ed::deadline_infinite && completion_values.empty());
    auto* held = t.get(3);
    assert(held->pins == 1 && !t.close_all() && held->references == 1);
    assert(release_linux_io_waits() && !held->references && byte == 31 && completion_values.empty());
    std::puts("MWH_THREAD_HOST socket_failed_park_rearm_and_exit_releases_pin PASS");
}

// Independent x86-64 msghdr, single iovec and CMSG_SPACE(sizeof(int)).
struct host_rights_message {
    u8 byte = 87;
    struct { u64 length; i32 level, type, fd, pad; } control{20, 1, 1, 5, 0};
    u64 vector[2]{reinterpret_cast<u64>(&byte), 1};
    u64 header[7]{0, 0, reinterpret_cast<u64>(vector), 1, reinterpret_cast<u64>(&control), 24, 0};
    u64 address() { return reinterpret_cast<u64>(header); }
};

static void message_park_and_reuse() {
    using namespace xos::mwh;
    socket_scenario s;
    auto& t = s.table;
    assert(t.eventfd(19, 0) == 5);
    auto* original = t.get(5);
    u8 bytes[2048]{};
    const auto buffer = reinterpret_cast<u64>(bytes);
    expect_reply(call(100, 1, 3, buffer, sizeof(bytes)), 2048);
    host_rights_message send, receive;
    expect_reply(call(101, 46, 3, send.address(), 0x40), -11);
    reject_delay = true;
    expect_reply(call(101, 46, 3, send.address(), 0), -11);
    reject_delay = false;
    assert(original->references == 1 && !t.get(3)->pins && delays.empty());
    s.park(46, send.address(), 0x4000);
    assert(original->references == 2 && !t.close(5) && t.eventfd(37, 0) == 5);
    assert(notify_linux_pollers(1) && interrupted_tids.empty());
    send.control.fd = -1;
    expect_reply(call(100, 0, 4, buffer, sizeof(bytes)), 2048);
    capture_poll(101);
    assert(completion_values.size() == 1 && completion_values.back() == 1 && !t.get(3)->pins);
    receive.byte = 0;
    expect_reply(call(100, 47, 4, receive.address(), 0x40000000), 1);
    assert(receive.byte == 87 && receive.control.fd == 6 && t.fcntl(6, 1, 0) == 1);
    assert(t.get(6) == original && original->references == 1 && original->counter == 19 && t.get(5)->counter == 37);
    std::puts("MWH_THREAD_HOST sendmsg_failed_park_and_blocked_sender_keeps_original_rights PASS");

    host_rights_message view;
    view.byte = 0;
    s.park(47, view.address(), 0x40000002); // PEEK | CMSG_CLOEXEC
    view.vector[0] = 1;
    send.control.fd = 5;
    expect_reply(call(100, 46, 4, send.address(), 0), 1);
    capture_poll(101);
    assert(completion_values.size() == 2 && completion_values.back() == 1 && !t.get(3)->pins);
    assert(view.byte == 87 && view.control.fd == 7 && t.fcntl(7, 1, 0) == 1 && t.get(7) == t.get(5));
    assert(t.get(5)->references == 3);
    expect_reply(call(101, 0, 3, buffer, 1), 1);
    assert(bytes[0] == 87 && t.get(5)->references == 2);
    std::puts("MWH_THREAD_HOST recvmsg_blocked_peek_immutable_vector_and_read_discard PASS");
}

static void message_sender_cancellation() {
    using namespace xos::mwh;
    for (const bool restart : {false, true}) {
        socket_scenario s(restart);
        auto& t = s.table;
        assert(t.eventfd(7, 0) == 5);
        auto* original = t.get(5);
        u8 bytes[2048]{};
        const auto buffer = reinterpret_cast<u64>(bytes);
        expect_reply(call(100, 1, 3, buffer, sizeof(bytes)), 2048);
        host_rights_message send, receive;
        s.park(46, send.address(), 0x4000);
        assert(!t.close(5) && t.eventfd(11, 0) == 5 && original->references == 1);
        assert(notify_linux_pollers(1));
        expect_reply(call(100, 234, 1, 2, 10), 0);
        capture_poll(101);
        assert(!original->references && !t.get(3)->pins && t.get(5)->references == 1);
        return_from_io_handler();
        expect_reply(call(100, 0, 4, buffer, sizeof(bytes)), 2048);
        if (restart) {
            assert(restored.instruction == 0x40001000 && restored.rax == 46 && restored.rdx == 0x4000);
            expect_reply(call(101, restored.rax, restored.rdi, restored.rsi, restored.rdx), 1);
            expect_reply(call(100, 47, 4, receive.address(), 0x40), 1);
            assert(receive.control.fd == 6 && t.get(6) == t.get(5) && t.get(6)->counter == 11);
        } else {
            assert(restored.instruction == 0x40001002 && static_cast<i64>(restored.rax) == -4);
            expect_reply(call(100, 47, 4, receive.address(), 0x40), -11);
            assert(!t.get(6));
        }
    }
    std::puts("MWH_THREAD_HOST sendmsg_cancel_drops_rights_restart_resolves_new_fd PASS");
}
// A failed backing_release is terminal. Even a SIGPIPE frame must wait
// until the blocked operation has released its last SCM_RIGHTS reference.
static void message_backing_release() {
    using namespace xos::mwh;
    enum destination { masked, handler, discard };
    bool passed = true;
    for (auto path : {masked, handler, discard}) for (bool fail : {true, false}) {
        host_descriptors s;
        auto& t = s.table;
        start_io(t, true);
        static bool inject, resumed;
        static unsigned releases;
        inject = fail;
        resumed = false;
        releases = 0;
        constexpr u64 backing = 0x100000000000ull;
        auto change = [](u64 address, bool create) -> i64 {
            assert(address == backing);
            if (create) return 0;
            ++releases;
            resumed = !completion_values.empty() || restored.instruction;
            return inject ? -5 : 0;
        };
        u32 pair[2]{};
        expect_reply(call(100, 53, 1, 1, 0, reinterpret_cast<u64>(pair)), 0);
        assert(pair[0] == 3 && pair[1] == 4 && t.memfd(0, backing, change) == 5);
        auto* held = t.get(5);
        assert(!held->memory->resize(4096));
        host_rights_message msg;
        u8 bytes[2048]{};
        const u64 buffer = reinterpret_cast<u64>(bytes);
        if (path == discard) {
            // An ordinary read discards the queued attachment during capture.
            assert(call(101, 0, 3, buffer, 1).action == thread_action::consumed);
            expect_reply(call(100, 46, 4, msg.address()), 1);
        } else {
            u64 mask = signal_bit(13);
            signal_action action{0x40008000, signal_restorer, 0x40009000, 0};
            if (path == masked) expect_reply(call(101, 14, 0, reinterpret_cast<u64>(&mask), 0, 8), 0);
            else expect_reply(call(100, 13, 13, reinterpret_cast<u64>(&action), 0, 8), 0);
            expect_reply(call(100, 1, 3, buffer, sizeof(bytes)), 2048);
            captured.rax = 46; captured.rdi = 3; captured.rsi = msg.address();
            assert(call(101, 46, 3, msg.address()).action == thread_action::consumed);
        }
        assert(t.get(3)->pins == 1 && held->references == 2 && !t.close(5) && held->references == 1);
        if (path != discard) assert(!t.close(4) && notify_linux_pollers(1));
        assert(!releases && interrupted_tids.size() == 1 && interrupted_tids[0] == 101);
        ed::event event{};
        event.binding = 1; event.token = 900; event.target_tid = 101;
        const auto result = linux_signal_on_interrupt(1, event, ed::event_kind::deadline_wait, copy_target);
        assert(releases == 1 && !held->references && t.backing_failed() == fail);
        const bool fatal = result.action == thread_action::fatal;
        if (resumed || (fail && (!fatal || !completion_values.empty() || restored.instruction))) {
            std::fprintf(stderr, "MWH_MEMFD_RELEASE %s injected=%d fatal=%d op5=%zu op23=%d resumed_at_release=%d\n",
                         path == masked ? "sendmsg" : path == handler ? "SIGPIPE" : "read",
                         fail, fatal, completion_values.size(), !!restored.instruction, resumed);
            passed = false;
        }
        if (!fail) {
            assert(result.action == thread_action::consumed && !t.get(3)->pins);
            if (path == handler) {
                assert(restored.rdi == 13);
                return_from_io_handler();
                assert(static_cast<i64>(restored.rax) == -32);
            } else {
                assert(completion_values.size() == 1 && !restored.instruction);
                assert(static_cast<i64>(completion_values[0]) == (path == masked ? -32 : 1));
                if (path == discard) assert(bytes[0] == msg.byte);
            }
        }
        const bool released = release_linux_io_waits();
        assert((released || fail) && t.close_all() == (fail ? -4096 : 0) && releases == 1);
    }
    assert(passed);
    std::puts("MWH_THREAD_HOST memfd_rights_release_before_completion_restore_or_discard PASS");
}

static void packet_sender_admission() {
    for (const bool exhaust_rights : {false, true}) {
        socket_scenario s(true, 5);
        auto& t = s.table;
        assert(t.eventfd(17, 0) == 5);
        host_rights_message small, send, receive;
        u8 bytes[2048]{};
        const auto buffer = reinterpret_cast<u64>(bytes);
        if (exhaust_rights) {
            for (u32 i = 0; i < 3; ++i) expect_reply(call(100, 46, 3, small.address()), 1);
            expect_reply(call(100, 1, 3, buffer, 2044), 2044);
        } else {
            expect_reply(call(100, 1, 3, buffer, 1), 1);
            expect_reply(call(100, 1, 3, buffer, 2047), 2047);
        }
        u64 value = 0x123456789abcdef0ULL, received = 0;
        send.vector[0] = reinterpret_cast<u64>(&value);
        send.vector[1] = sizeof(value);
        s.park(46, send.address(), 0);
        if (exhaust_rights) {
            // The fourth batch fits in the last byte. The blocked fifth
            // sender now has a terminal ENOBUFS even though no bytes fit.
            expect_reply(call(100, 46, 3, small.address()), 1);
            capture_poll(101);
            assert(completion_values.size() == 1 && static_cast<i64>(completion_values.back()) == -105);
            assert(!t.get(3)->pins && t.get(5)->references == 5);
            assert(!t.close(4) && t.get(5)->references == 1);
        } else {
            expect_reply(call(100, 0, 4, buffer, sizeof(bytes)), 1);
            assert((t.get(3)->socket_ready() & 4) && interrupted_tids.empty() && t.get(5)->references == 2);
            expect_reply(call(100, 0, 4, buffer, sizeof(bytes)), 2047);
            capture_poll(101);
            assert(completion_values.size() == 1 && completion_values.back() == 8 && !t.get(3)->pins);
            receive.vector[0] = reinterpret_cast<u64>(&received);
            receive.vector[1] = sizeof(received);
            expect_reply(call(100, 47, 4, receive.address(), 0x40), 8);
            assert(received == value && receive.control.fd == 6 && t.get(6) == t.get(5));
        }
    }
    std::puts("MWH_THREAD_HOST seqpacket_whole_record_wake_and_rights_limit PASS");
}

static void packet_empty_notifications() {
    socket_scenario s(true, 5);
    u8 byte = 93;
    const auto buffer = reinterpret_cast<u64>(&byte);
    s.park(0, buffer, 1);
    expect_reply(call(100, 1, 4, 0, 0), 0);
    assert(interrupted_tids.size() == 1 && interrupted_tids.back() == 101);
    expect_reply(call(100, 0, 3, 0, 0), 0); // A zero-count read leaves this record queued.
    assert(s.table.get(3)->socket_has_packet() && interrupted_tids.size() == 1);
    capture_poll(101);
    assert(completion_values.size() == 1 && !completion_values.back() && byte == 93);
    expect_reply(call(101, 45, 3, buffer, 1, 0x40), -11);

    for (u32 i = 0; i < 16; ++i) expect_reply(call(100, 1, 3, 0, 0), 0);
    interrupted_tids.clear();
    s.park(1, 0, 0);
    expect_reply(call(100, 0, 4, 0, 0), 0);
    assert(interrupted_tids.empty());
    expect_reply(call(100, 0, 4, buffer, 1), 0);
    capture_poll(101);
    assert(completion_values.size() == 2 && !completion_values.back() && !s.table.get(3)->pins);
    expect_reply(call(100, 44, 3, 0, 0, 0x40), -11);
    std::puts("MWH_THREAD_HOST seqpacket_empty_write_read_and_record_slot_notifications PASS");
}
struct pipe_scenario : host_descriptors {
    explicit pipe_scenario(bool restart = true) {
        start_io(table, restart);
        u32 pair[2]{};
        expect_reply(call(100, 22, reinterpret_cast<u64>(pair)), 0);
        assert(pair[0] == 3 && pair[1] == 4);
    }
    ~pipe_scenario() { assert(xos::mwh::release_linux_io_waits() && !table.close_all()); }
    void park(u64 number, u32 fd, u64 address, u64 count) {
        captured.rax = number; captured.rdi = fd; captured.rsi = address; captured.rdx = count;
        const auto previous = delays.size();
        assert(call(101, number, fd, address, count).action == xos::mwh::thread_action::consumed);
        assert(delays.size() == previous + 1 && delays.back() == ed::deadline_infinite && table.get(fd)->pins == 1);
    }
    void close_fd(u32 fd) {
        assert(!table.close(fd) && xos::mwh::notify_linux_pollers(1));
    }
};

static void pipe_atomic_rearm() {
    for (bool vectored : {false, true}) {
        pipe_scenario s;
        u8 input[4096], output[4096]{};
        for (u32 i = 0; i < sizeof(input); ++i) input[i] = static_cast<u8>(i + 1);
        const u64 src = reinterpret_cast<u64>(input), dst = reinterpret_cast<u64>(output);
        u64 gather[] = {src, 123, src + 123, 3973};
        u64 scatter[] = {dst, 2049, dst + 2049, 2047};
        expect_reply(call(100, 1, 4, dst, 4096), 4096);
        if (vectored) {
            s.park(20, 4, reinterpret_cast<u64>(gather), 2);
            gather[1] = 0; // Retry uses the original vector layout.
        } else s.park(1, 4, src, 4096);
        expect_reply(call(100, 0, 3, dst, 4095), 4095);
        assert(interrupted_tids.empty() && s.table.get(3)->pipe_bytes() == 1);
        expect_reply(call(100, 0, 3, dst, 1), 1);
        // A competing writer takes one byte before the first capture. The
        // original operation must rearm with its pin and zero bytes published.
        expect_reply(call(100, 1, 4, src, 1), 1);
        capture_poll(101);
        assert(delays.size() == 2 && completion_values.empty() && s.table.get(4)->pins == 1);
        assert(s.table.get(3)->pipe_bytes() == 1);
        expect_reply(call(100, 0, 3, dst, 1), 1);
        assert(output[0] == input[0]);
        capture_poll(101);
        assert(completion_values.size() == 1 && completion_values[0] == 4096 && !s.table.get(4)->pins);
        expect_reply(call(100, 19, 3, reinterpret_cast<u64>(scatter), 2), 4096);
        assert(!std::memcmp(input, output, sizeof(input)) && !s.table.get(3)->pipe_bytes());
    }
    std::puts("MWH_THREAD_HOST pipe_atomic_write_writev_rearm_and_wrapped_readv PASS");
}

static void pipe_alias_and_eof() {
    pipe_scenario s;
    u8 bytes[2]{}, input[2]{31, 47};
    const u64 src = reinterpret_cast<u64>(input), dst = reinterpret_cast<u64>(bytes);
    u64 scatter[] = {dst + 1, 1, dst, 1};
    u32 replacement[2]{};
    auto* original = s.table.get(3);
    assert(s.table.dup(4) == 5);
    s.park(19, 3, reinterpret_cast<u64>(scatter), 2);
    scatter[0] = dst;
    s.close_fd(3);
    expect_reply(call(100, 293, reinterpret_cast<u64>(replacement), 0x80800), 0);
    assert(replacement[0] == 3 && replacement[1] == 6);
    expect_reply(call(100, 0, 3, dst, 1), -11);
    expect_reply(call(100, 1, 6, src, 1), 1);
    s.close_fd(4);
    assert(interrupted_tids.empty() && original->pins == 1);
    expect_reply(call(100, 1, 5, src, 2), 2);
    capture_poll(101);
    assert(completion_values.size() == 1 && completion_values[0] == 2 && !original->references);
    assert(bytes[0] == 47 && bytes[1] == 31 && (s.table.get(5)->pipe_ready() & 8));
    expect_reply(call(100, 0, 3, dst, 1), 1);
    assert(bytes[0] == 31 && !s.table.fcntl(3, 4, 0));
    s.park(0, 3, dst, 1);
    s.close_fd(6);
    capture_poll(101);
    assert(completion_values.size() == 2 && !completion_values.back() && bytes[0] == 31);
    std::puts("MWH_THREAD_HOST pipe_readv_pin_fd_reuse_last_alias_eof PASS");
}

static void pipe_signal_races() {
    using namespace xos::mwh;
    for (bool restart : {false, true}) {
        pipe_scenario s(restart);
        u8 byte = 55;
        const u64 dst = reinterpret_cast<u64>(&byte);
        s.park(0, 3, dst, 1);
        expect_reply(call(100, 234, 1, 2, 10), 0);
        capture_poll(101);
        assert(!s.table.get(3)->pins && byte == 55);
        return_from_io_handler();
        if (restart) {
            assert(restored.instruction == 0x40001000 && restored.rax == 0 && restored.rdi == 3);
            u8 data = 21;
            expect_reply(call(100, 1, 4, reinterpret_cast<u64>(&data), 1), 1);
            expect_reply(call(101, restored.rax, restored.rdi, restored.rsi, restored.rdx), 1);
            assert(byte == data);
        } else assert(restored.instruction == 0x40001002 && static_cast<i64>(restored.rax) == -4);
    }
    pipe_scenario s;
    signal_action handler{0x40008000, signal_restorer | signal_restart, 0x40009000, 0};
    expect_reply(call(100, 13, 13, reinterpret_cast<u64>(&handler), 0, 8), 0);
    u8 data[4096]{};
    const u64 src = reinterpret_cast<u64>(data);
    expect_reply(call(100, 1, 4, src, sizeof(data)), 4096);
    s.park(1, 4, src, 1);
    s.close_fd(3);
    capture_poll(101);
    assert(restored.rdi == 13 && !s.table.get(4)->pins && !threads[1].pending_signals);
    return_from_io_handler();
    assert(restored.instruction == 0x40001002 && static_cast<i64>(restored.rax) == -32);
    std::puts("MWH_THREAD_HOST pipe_read_eintr_restart_and_blocked_writer_sigpipe PASS");
}


// Stub only the far side of the byte stream. All descriptor, vectored I/O,
// signal, wait and subscription processing above it uses production code.
namespace xos::mwh::x11_bridge {
static u32 opens, closes, send_limit, incoming;
static bool eof, connected, reject;
static u8 source[2048];
static std::vector<u8> sent;
i64 open() {
    assert(!connected);
    if (reject) return -111;
    ++opens;
    connected = true;
    eof = false;
    incoming = send_limit = 0;
    sent.clear();
    return 0;
}
void close() { assert(connected); connected = false; ++closes; }
i64 send(const u8* data, u32 bytes) {
    assert(connected && bytes);
    if (!send_limit) return -11;
    const auto count = bytes < send_limit ? bytes : send_limit;
    sent.insert(sent.end(), data, data + count);
    send_limit -= count;
    return count;
}
i64 receive(u8* data, u32 capacity) {
    assert(connected && capacity);
    if (!incoming) return eof ? 0 : -11;
    const auto count = incoming < capacity ? incoming : capacity;
    std::memcpy(data, source, count);
    incoming -= count;
    std::memmove(source, source + count, incoming);
    return count;
}
}
struct display_scenario : host_descriptors {
    xos::mwh::linux_display display{};
    struct { u16 family; char path[108]; } name{1, "/tmp/.X11-unix/X0"};
    static constexpr u32 length = 2 + sizeof("/tmp/.X11-unix/X0");
    display_scenario() { start_io(table, true); }
    ~display_scenario() {
        using namespace xos::mwh;
        assert(release_linux_io_waits() && !table.close_all());
        assert(!display.active() && !x11_bridge::connected && x11_bridge::opens == x11_bridge::closes);
    }
    i64 connect(u32 fd, u32 bytes = length) {
        return display.connect(table, fd, reinterpret_cast<u64>(&name), bytes, copy_target);
    }
    void service() { assert(display.service(1, xos::mwh::notify_linux_display)); }
    void open() {
        assert(display.socket(table, 1, 1, 0) == 3 && !connect(3));
    }
};
static void display_admission() {
    using namespace xos::mwh;
    namespace bridge = x11_bridge;
    display_scenario s;
    auto& t = s.table;
    auto& display = s.display;
    assert(display.socket(t, 2, 1, 0) == -97 && display.socket(t, 1, 2, 0) == -94);
    assert(display.socket(t, 1, 0x101, 0) == -22 && display.socket(t, 1, 1, 1) == -93);
    assert(display.socket(t, 1, 0x80801, 0) == 3);
    assert(t.fcntl(3, 1, 0) == 1 && t.fcntl(3, 3, 0) == 0x802);
    assert(s.connect(0) == -88 && s.connect(4) == -9 && s.connect(3, 2) == -22 && s.connect(3, 111) == -22);
    assert(display.connect(t, 3, 1, s.length, copy_target) == -14);
    expect_reply(call(100, 0, 3, 0, 1), -107);
    expect_reply(call(100, 1, 3, 0, 1), -107);
    expect_reply(call(100, 48, 3, 0), -107);
    s.name.family = 2;
    assert(s.connect(3) == -97);
    s.name.family = 1;
    s.name.path[sizeof("/tmp/.X11-unix/X0") - 2] = '1';
    assert(s.connect(3) == -111);
    s.name.path[sizeof("/tmp/.X11-unix/X0") - 2] = '0';
    assert(s.connect(3, s.length - 2) == -111);
    bridge::reject = true;
    assert(s.connect(3) == -111 && !display.active() && !bridge::connected);
    bridge::reject = false;
    assert(!s.connect(3, sizeof(s.name)) && s.connect(3) == -106);
    assert(display.socket(t, 1, 1, 0) == 4 && s.connect(4) == -111);
    assert(t.eventfd(1, 0) == 5);
    host_rights_message rights;
    expect_reply(call(100, 46, 3, rights.address()), -95);
    assert(t.get(5)->references == 1);
    expect_reply(call(100, 55, 3, 1, 17), -92);
    assert(!t.close(3) && !display.active());
    std::memmove(s.name.path + 1, s.name.path, sizeof("/tmp/.X11-unix/X0"));
    s.name.path[0] = 0;
    assert(s.connect(4, s.length + 1) == -111 && !s.connect(4));
    assert(t.dup(4) == 3 && !t.close(4) && display.active());
    auto* held = t.pin(3);
    assert(held && !t.close(3) && display.active() && !t.unpin(*held) && !display.active());
    for (u32 i = 0; i < linux_descriptors::socket_limit; ++i) assert(display.socket(t, 1, 1, 0) >= 0);
    assert(display.socket(t, 1, 1, 0) == -23);
    assert(!t.close(3) && display.socket(t, 1, 1, 0) == 3 && !s.connect(3));
    std::puts("MWH_THREAD_HOST display_admission_names_rights_capacity_and_last_pin PASS");
}
static void display_vectors() {
    using namespace xos::mwh;
    namespace bridge = x11_bridge;
    display_scenario s;
    s.open();
    u8 bytes[2048]{};
    for (u32 index = 0; index < sizeof(bytes); ++index) bytes[index] = static_cast<u8>(index);
    const auto address = reinterpret_cast<u64>(bytes);
    expect_reply(call(100, 1, 3, address, 2048), 2048);
    u64 vectors[]{address + 1, 1, address, 2};
    const auto vector_address = reinterpret_cast<u64>(vectors);
    assert(call(101, 20, 3, vector_address, 2).action == thread_action::consumed);
    vectors[0] = address;
    s.service();
    assert(interrupted_tids.empty() && bridge::sent.empty());
    bridge::send_limit = 2;
    s.service();
    capture_poll(101);
    assert(completion_values.back() == 2 && bridge::sent.size() == 2);
    bridge::send_limit = 2048;
    s.service();
    s.service();
    assert(bridge::sent.size() == 2050 && !std::memcmp(bytes, bridge::sent.data(), 2048));
    assert(bridge::sent[2048] == 1 && bridge::sent[2049] == 0);
    vectors[0] = address + 1;
    assert(call(101, 19, 3, vector_address, 2).action == thread_action::consumed);
    vectors[0] = address;
    assert(!s.table.close(3) && s.display.active() && s.table.eventfd(71, 0) == 3);
    bridge::source[0] = 79;
    bridge::source[1] = 43;
    bridge::incoming = 2;
    s.service();
    capture_poll(101);
    assert(completion_values.back() == 2 && bytes[0] == 43 && bytes[1] == 79);
    assert(!s.display.active() && s.table.get(3)->counter == 71);
    std::puts("MWH_THREAD_HOST display_blocked_vector_snapshot_short_write_wrap_and_fd_reuse PASS");
}
static void display_readiness() {
    using namespace xos::mwh;
    namespace bridge = x11_bridge;
    display_scenario s;
    s.open();
    expect_reply(call(100, 291), 4);
    host_epoll_event interest{0x80000001, 12, 34}, output{};
    expect_reply(call(100, 233, 4, 1, 3, reinterpret_cast<u64>(&interest)), 0);
    const auto out = reinterpret_cast<u64>(&output);
    assert(call(101, 232, 4, out, 1, 250).action == thread_action::consumed);
    s.service();
    assert(interrupted_tids.empty());
    bridge::source[0] = 65;
    bridge::incoming = 1;
    s.service();
    capture_poll(101);
    assert(output.events == 1 && output.low == 12 && output.high == 34 && completion_values.back() == 1);
    expect_reply(call(101, 232, 4, out, 1, 0), 0);
    bridge::source[0] = 66;
    bridge::incoming = 1;
    s.service();
    expect_reply(call(101, 232, 4, out, 1, 0), 1);
    u8 bytes[2]{};
    const auto dst = reinterpret_cast<u64>(bytes);
    u64 vectors[]{dst, 1, 1, 1};
    expect_reply(call(100, 19, 3, reinterpret_cast<u64>(vectors), 2), -14);
    assert(s.table.get(3)->socket_bytes() == 2);
    expect_reply(call(100, 45, 3, dst, 2, 2), 2);
    assert(bytes[0] == 65 && bytes[1] == 66);
    expect_reply(call(100, 0, 3, dst, 2), 2);
    host_poll_fd row{3, 1, 0};
    assert(call(101, 7, reinterpret_cast<u64>(&row), 1, 250).action == thread_action::consumed);
    bridge::eof = true;
    s.service();
    capture_poll(101);
    assert(row.revents == 0x11 && !s.display.active());
    expect_reply(call(100, 0, 3, dst, 2), 0);
    expect_reply(call(100, 44, 3, dst, 1, 0x4000), -32);
    assert(s.display.socket(s.table, 1, 1, 0) == 5 && !s.connect(5));
    assert(!s.table.close(3) && s.display.active());
    std::puts("MWH_THREAD_HOST display_poll_epoll_repeated_edges_efault_eof_and_reconnect PASS");
}
static void process_groups() {
    using namespace xos::mwh;
    reset();
    ed::event source{};
    source.target_tid = 100;
    assert(prepare_linux_process(source) == -95);
    assert(call(101, 60).action == thread_action::consumed);
    // PID allocation shares a monotone namespace with the exited worker.
    assert(prepare_linux_process(source) == 3);
    const auto bit = signal_bit(10);
    threads[0].signal_mask = bit;
    threads[0].thread_pointer = 0x40006000;
    threads[0].alternate = {0x40002000, 0, 0, 8192};
    threads[0].pending_signals = group->pending = bit;
    threads[0].robust_head = 0x4000;
    group->actions[9].handler = 1;
    group->targets[9] = 100;
    u32 tid_word = 3;
    inherit_linux_process(1, 19, reinterpret_cast<u64>(&tid_word));
    select_linux_process(1, false);
    auto child_call = [](u64 number, u64 a = 0, u64 b = 0, u64 c = 0) {
        ed::event event{};
        event.target_tid = 902;
        event.token = 42;
        event.number = number;
        event.arguments[0] = a; event.arguments[1] = b; event.arguments[2] = c;
        return linux_thread_call(19, event, copy_target);
    };
    expect_reply(child_call(39), 3);
    expect_reply(child_call(186), 3);
    expect_reply(child_call(110), 1);
    assert(threads[0].thread_pointer == 0x40006000 && threads[0].signal_mask == bit);
    assert(threads[0].alternate.address == 0x40002000 && group->actions[9].handler == 1);
    assert(!threads[0].pending_signals && !group->pending && !group->targets[9] && !threads[0].robust_head);
    configure_linux_signal_frames(true);
    expect_reply(child_call(234, 3, 3, 0), 0);
    expect_reply(child_call(62, 1, 0), -3);
    expect_reply(child_call(56, required_clone_flags, 0x2000), -95);
    group->actions[9] = {};
    assert(child_call(60, 39).action == thread_action::consumed);
    assert(!tid_word && retired_binding == 19 && completion_values.back() == 39);
    select_linux_process(0, true);
    expect_reply(call(100, 39), 1);
    expect_reply(call(100, 110), 0);
    assert(threads[0].pending_signals == bit && group->pending == bit && group->targets[9] == 100);
    assert(group->actions[9].handler == 1 && threads[0].robust_head == 0x4000);
    expect_reply(call(100, 56, required_clone_flags, 0x2000), -95);
    select_linux_process(0, false);
    assert(prepare_linux_process(source) == 4);
    expect_reply(call(100, 56, required_clone_flags, 0x2000), 4);
    std::puts("MWH_THREAD_HOST process_identity_signals_and_tid_namespace PASS");
}
int main() {
    process_groups();
    display_admission();
    display_vectors();
    display_readiness();
    namespaces();
    futex_updates();
    robust_pending();
    robust_owned();
    signal_pending_before_park();
    asynchronous_signal_routing();
    asynchronous_signal_passthrough();
    signal_restart_before_park();
    signal_stack_policy();
    signal_stack_frames();
    sleep_deadlines();
    signal_suspension();
    signal_waiting();
    signal_wait_shared_routing();
    eventfd_signal_races();
    eventfd_rearm_and_cleanup();
    poll_immediate();
    poll_competing_waiters();
    poll_interruption();
    poll_timeout_and_reuse();
    pwait_validation();
    pwait_signal_frames();
    pwait_capture_priority();
    pwait_deadline_order();
    epoll_wait_lifetime();
    epoll_timeout_and_delivery();
    socket_wait_identity();
    socket_backpressure();
    socket_signal_races();
    socket_sigpipe();
    socket_rearm_and_exit();
    socket_terminated_waiter();
    message_park_and_reuse();
    message_sender_cancellation();
    message_backing_release();
    packet_sender_admission();
    packet_empty_notifications();
    pipe_atomic_rearm();
    pipe_alias_and_eof();
    pipe_signal_races();
}
'''


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--sanitize', action='store_true')
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix='xos_mwh_threads_') as temporary:
        path = Path(temporary)
        (path / 'xos').mkdir()
        (path / 'xos/execution_domain.hpp').write_text(EXECUTION_HEADER)
        (path / 'xos/thread_abi.hpp').write_text(THREAD_HEADER)
        (path / 'probe.cpp').write_text(FIXTURE)
        command = [os.environ.get('CXX', 'c++'), '-std=c++20', '-O1', '-g', '-Wall', '-Wextra',
                   '-Werror', '-I', str(path), '-I', str(ROOT / 'src/shared/include'),
                   '-I', str(ROOT / 'src/user/mwh'), str(path / 'probe.cpp'),
                   str(ROOT / 'src/user/mwh/linux_signal_frame.cpp'), '-o', str(path / 'probe')]
        if args.sanitize:
            command.extend(['-fsanitize=address,undefined', '-fno-omit-frame-pointer'])
        subprocess.run(command, check=True)
        subprocess.run([str(path / 'probe')], check=True)


if __name__ == '__main__':
    main()
