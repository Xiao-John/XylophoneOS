#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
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
#include <vector>
#include "linux_threads.cpp"
using namespace xos;
namespace ed = xos::execution_domain;
struct native_wait { u64 tid, address; bool active; };
static std::vector<native_wait> waits;
static std::vector<u64> interrupted_tids;
static std::vector<u64> completion_values;
static std::vector<ed::wait_seed> parked_seeds;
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
        completion_values.push_back(input.value);
        return 0;
    }
    if (input.action == operation::context_start || input.action == operation::context_abort ||
        input.action == operation::context_finish || input.action == operation::thread_pointer) return 0;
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
    for (auto& thread : threads) thread = {};
    for (auto& action : signal_actions) action = {};
    for (auto& target : process_signal_targets) target = 0;
    process_pending_signals = 0;
    configure_linux_signal_frames(false);
    current_binding = 0; next_tid = 2; next_native_tid = 101;
    waits.clear(); wakes = 0;
    interrupted_tids.clear();
    completion_values.clear();
    parked_seeds.clear();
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
    assert(interrupted_tids.back() == 102 && process_signal_targets[9] == 102);
    threads[0].signal_mask = 0;
    assert(!next_signal(threads[0], 0).number && next_signal(threads[2], 0).number == 10);
    u64 mask = user;
    expect_reply(call(102, 14, 0, reinterpret_cast<u64>(&mask), 0, 8), 0);
    assert(interrupted_tids.back() == 100 && process_signal_targets[9] == 100);
    assert(next_signal(threads[0], 0).number == 10);
    assert(call(100, 60, 0).action == thread_action::consumed);
    assert(!process_signal_targets[9] && process_pending_signals == user);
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
int main() {
    namespaces();
    robust_pending();
    robust_owned();
    signal_pending_before_park();
    asynchronous_signal_routing();
    asynchronous_signal_passthrough();
    signal_restart_before_park();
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
