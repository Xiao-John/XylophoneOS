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
#include <xos/abi_types.hpp>
namespace xos {
inline constexpr u64 sys_clock_monotonic = 46, sys_clock_realtime = 64;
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
static u64 current_tid, next_native_tid = 101;
static int wakes;
namespace xos::sdk {
i64 syscall(u64 number) { return number == sys_clock_realtime ? 2000000000 : 1000000000; }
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
    if (input.action == operation::context_start || input.action == operation::context_abort ||
        input.action == operation::context_finish || input.action == operation::complete ||
        input.action == operation::thread_pointer) return 0;
    if (input.action == operation::context_park) {
        const auto& seed = *reinterpret_cast<const wait_seed*>(input.buffer);
        if (seed.address < 4096 || (seed.address & 3)) return static_cast<i64>(result::address);
        if (*reinterpret_cast<u32*>(seed.address) != seed.expected) return static_cast<i64>(result::again);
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
    current_binding = 0; next_tid = 2; next_native_tid = 101;
    waits.clear(); wakes = 0;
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
int main() { namespaces(); robust_pending(); robust_owned(); }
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
                   '-I', str(ROOT / 'src/user/mwh'), str(path / 'probe.cpp'), '-o', str(path / 'probe')]
        if args.sanitize:
            command.extend(['-fsanitize=address,undefined', '-fno-omit-frame-pointer'])
        subprocess.run(command, check=True)
        subprocess.run([str(path / 'probe')], check=True)


if __name__ == '__main__':
    main()
