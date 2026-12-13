#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Exercise the production MWH epoll and descriptor headers against Linux x86-64 event records."""
import argparse
import os
from pathlib import Path
import shlex
import subprocess
import tempfile

root = Path(__file__).resolve().parents[1]

fixture = r'''
#include <cassert>
#include <cstdio>
#include <cstring>
#include "linux_epoll.hpp"
using namespace xos;
using mwh::linux_description;

// Independent Linux x86-64 wire format, including unaligned data at offset 4.
struct record {
    u32 mask, low, high;
    u64 data() const { return low | (static_cast<u64>(high) << 32); }
};
static_assert(sizeof(record) == 12);
constexpr u32 add = 1, remove_watch = 2, modify = 3, input = 1, output = 4;
constexpr u32 edge = 0x80000000, once = 0x40000000;
constexpr u64 first = 0xfedcba9876543210ULL, second = 0x123456789abcdef0ULL;
static record records[2];
static u32 copied, writable;

static i64 copy_target(u64 address, void* buffer, u64 length, bool write) {
    if (address < 4096) return -3;
    assert(length == sizeof(record));
    if (write) {
        assert(copied < 2 && address == reinterpret_cast<u64>(&records[copied]));
        if (copied >= writable) return -3;
        std::memcpy(&records[copied++], buffer, length);
    } else {
        std::memcpy(buffer, reinterpret_cast<const void*>(address), length);
    }
    return length;
}

struct scenario {
    mwh::linux_descriptors table{};
    mwh::linux_epoll ep{};
    scenario() {
        table.init([](u32 handle) -> i64 { return handle == 17 ? 0 : -5; });
        assert(table.epoll(0x80000) == 3 && table.eventfd(0, 1) == 4);
    }
    ~scenario() { assert(table.close_all() == 0); }
    i64 ctl(u32 operation, u32 fd, u32 mask = input, u64 data = first, u32 queue = 3) {
        record event{mask, static_cast<u32>(data), static_cast<u32>(data >> 32)};
        const u64 address = operation == remove_watch ? 1 : reinterpret_cast<u64>(&event);
        return ep.control(table, queue, operation, fd, address, copy_target);
    }
    i64 take(u32 maximum = 1, u32 capacity = 2, linux_description* pinned = nullptr) {
        copied = 0;
        writable = capacity;
        auto& queue = pinned ? *pinned : *table.get(3);
        const auto count = ep.collect(queue, reinterpret_cast<u64>(records), maximum, copy_target);
        assert(count < 0 ? !copied : count == copied);
        return count;
    }
    void write_counter(u32 fd, u64 amount) {
        auto& event = *table.get(fd);
        assert(event.counter_write(amount) == 8);
        ep.changed(event, true);
    }
};

static void control_and_rotation() {
    scenario s;
    assert(s.ep.collect(*s.table.get(3), ~u64{0}, 1, copy_target) == -14);
    assert(s.ep.collect(*s.table.get(3), (u64{1} << 47) - 12, 2, copy_target) == -14);
    assert(s.table.epoll(1) == -22 && s.table.get(3)->is_epoll() && s.table.seek(3, 0, 0) == -29);
    assert(s.table.fcntl(3, 1, 0) == 1 && s.table.fcntl(3, 3, 0) == 2);
    assert(s.table.dup(3) == 5 && s.table.epoll(0) == 6 && s.table.open(17, 5, 0) == 7);
    assert(s.ctl(0, 4) == -22 && s.ctl(add, 256) == -9 && s.ctl(add, 4, input, first, 4) == -22);
    assert(s.ctl(add, 5) == -22 && s.ctl(add, 6) == -95);
    assert(s.ctl(add, 1) == -1 && s.ctl(add, 7) == -1);
    assert(s.ctl(modify, 4) == -2 && s.ctl(remove_watch, 4) == -2 && s.ctl(add, 4, 2) == -22);
    assert(s.ep.control(s.table, 3, add, 4, 1, copy_target) == -14);
    assert(s.take(0) == -22 && s.take(0x7fffffffU / 12 + 1) == -22);
    assert(s.ctl(add, 4, input | 0x18) == 0 && s.ctl(add, 4, input, second, 5) == -17);
    assert(s.table.dup(4) == 8 && s.ctl(add, 8, output, second) == 0);
    s.write_counter(4, 2);
    u64 previous = 0;
    for (u32 i = 0; i < 4; ++i) {
        assert(s.take() == 1 && records[0].data() != previous);
        previous = records[0].data();
        assert((previous == first && records[0].mask == input) || (previous == second && records[0].mask == output));
    }
    assert(s.ctl(remove_watch, 4) == 0 && s.ctl(remove_watch, 8) == 0 && s.take() == 0);
    std::puts("MWH_EPOLL_HOST control_errors_wire_and_level_rotation PASS");
}

static void edge_and_rearm() {
    scenario s;
    assert(s.ctl(add, 4, edge | input) == 0 && !s.ep.ready(*s.table.get(3)));
    s.write_counter(4, 3);
    assert(s.take() == 1 && records[0].mask == input && s.take() == 0);
    auto& event = *s.table.get(4);
    u64 value = 0;
    assert(event.counter_read(value) == 8 && value == 1 && event.readable());
    s.ep.changed(event, false);
    assert(s.take() == 0); // A semaphore read only notifies writers.
    s.write_counter(4, 1);
    assert(s.take() == 1 && s.take() == 0);
    assert(s.ctl(modify, 4, input | output | edge | once, second) == 0);
    assert(s.take() == 1 && records[0].mask == 5 && records[0].data() == second);
    s.write_counter(4, 1);
    assert(!s.ep.ready(*s.table.get(3)) && s.take() == 0);
    assert(s.ctl(modify, 4, once | input) == 0 && s.take() == 1);
    assert(records[0].mask == input && records[0].data() == first && s.take() == 0);
    std::puts("MWH_EPOLL_HOST edge_and_oneshot_rearm PASS");
}

static void copy_failures() {
    scenario s;
    assert(s.table.eventfd(1, 0) == 5);
    assert(s.ctl(add, 4, edge | output) == 0 && s.ctl(add, 5, once | input, second) == 0);
    assert(s.take(2, 0) == -14 && s.ep.ready(*s.table.get(3)));
    assert(s.take(2, 1) == 1);
    const auto delivered = records[0].data();
    assert(s.take(2) == 1 && delivered != records[0].data());
    assert((delivered == first && records[0].data() == second) || (delivered == second && records[0].data() == first));
    assert(s.take(2) == 0);
    std::puts("MWH_EPOLL_HOST first_and_partial_copy_faults PASS");
}

static void identity_and_pins() {
    scenario s;
    auto* queue = s.table.pin(3);
    auto* original = s.table.pin(4);
    assert(queue && original && s.ctl(add, 4) == 0 && s.table.dup(4) == 5);
    assert(s.table.close(4) == 0 && s.table.eventfd(0, 0) == 4);
    s.ep.prune();
    assert(s.ctl(remove_watch, 4) == -2 && s.ctl(add, 4, input, second) == 0);
    s.write_counter(5, 1);
    assert(s.table.close(5) == 0 && s.table.close(3) == 0 && s.table.epoll(0) == 3);
    s.ep.prune();
    assert(s.take() == 0 && s.take(1, 1, queue) == 1 && records[0].data() == first);
    assert(s.table.unpin(*original) == 0);
    s.ep.prune();
    assert(!s.ep.ready(*queue));
    s.write_counter(4, 1);
    assert(s.take(1, 1, queue) == 1 && records[0].data() == second && s.take() == 0);
    assert(s.table.unpin(*queue) == 0);
    s.ep.prune();
    std::puts("MWH_EPOLL_HOST reused_fd_and_pinned_queue_identity PASS");
}

static void capacity() {
    scenario s;
    assert(s.table.epoll(0) == 5);
    for (u32 fd = 6; fd < 134; ++fd) {
        assert(s.table.eventfd(0, 0) == fd);
        assert(s.ctl(add, fd) == 0 && s.ctl(add, fd, input, second, 5) == 0);
    }
    assert(s.ctl(add, 4) == -28 && s.ctl(modify, 6) == 0);
    assert(s.ctl(remove_watch, 6) == 0 && s.ctl(add, 4) == 0 && s.ctl(add, 6) == -28);
    assert(s.table.close(5) == 0 && s.table.epoll(0) == 5);
    s.ep.prune();
    for (u32 fd = 6; fd < 134; ++fd) assert(s.ctl(add, fd, input, second, 5) == 0);
    assert(s.ctl(add, 6) == -28);
    std::puts("MWH_EPOLL_HOST global_watch_limit_and_recovery PASS");
}

int main() {
    control_and_rotation();
    edge_and_rearm();
    copy_failures();
    identity_and_pins();
    capacity();
}
'''


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--sanitize', action='store_true')
    args = parser.parse_args()
    compiler = shlex.split(os.environ.get('CXX', 'c++'))
    if not compiler:
        parser.error('CXX must name a compiler')
    with tempfile.TemporaryDirectory(prefix='xos_mwh_epoll_') as temporary:
        executable = Path(temporary) / 'probe'
        # Only the wire types of the execution domain are needed by target_copy.
        shim = Path(temporary) / 'xos'
        shim.mkdir()
        (shim / 'execution_domain.hpp').write_text('#include <xos/execution_domain_abi.hpp>\n')
        command = compiler + ['-std=c++20', '-O1', '-g', '-Wall', '-Wextra', '-Werror', '-UNDEBUG',
                              '-I', temporary, '-I', str(root / 'src/shared/include'), '-I', str(root / 'src/user/mwh')]
        if args.sanitize:
            command += ['-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-fno-omit-frame-pointer']
        subprocess.run(command + ['-x', 'c++', '-', '-o', str(executable)], input=fixture, text=True,
                       check=True, timeout=60)
        subprocess.run([str(executable)], check=True, timeout=60)


if __name__ == '__main__':
    main()
