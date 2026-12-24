#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Exercise the production MWH eventfd counters and descriptor pins."""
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
#include "linux_descriptors.hpp"
using namespace xos;
using mwh::linux_descriptors;

constexpr u32 semaphore = 1, nonblock = 0x800, cloexec = 0x80000;
constexpr u64 invalid = ~u64{0}, maximum = invalid - 1;
static u32 closes;
static i64 close_file(u32 handle) {
    assert(handle == 17 && !closes);
    ++closes;
    return 0;
}

static void counter_and_flags() {
    linux_descriptors table{};
    table.init(close_file);
    assert(table.open(17, 8, 0) == 3);
    u64 value = 42;
    for (u32 fd = 0; fd < 4; ++fd) {
        auto* other = table.get(fd);
        assert(!other->is_eventfd() && !other->readable() && !other->writable(0));
        assert(other->counter_write(1) == -22 && other->counter_read(value) == -22 && value == 42);
    }
    assert(table.eventfd(0, 2) == -22 && table.eventfd(~u32{0}, nonblock | cloexec) == 4);
    auto* event = table.get(4);
    assert(event->is_eventfd() && !event->semaphore && event->readable() && table.seek(4, 1, 0) == 0);
    assert(table.dup(4) == 5 && table.get(5) == event);
    assert(table.fcntl(4, 1, 0) == 1 && table.fcntl(5, 1, 0) == 0);
    assert(table.fcntl(5, 3, 0) == (2 | nonblock) && table.fcntl(5, 4, 0) == 0);
    assert(table.fcntl(4, 3, 0) == 2 && table.fcntl(3, 3, 0) == 0x8000);
    assert(table.get(5)->counter_read(value) == 8 && value == 0xffffffffULL && !event->readable());
    assert(event->counter_read(value) == -11 && value == 0xffffffffULL);
    assert(!event->writable(invalid) && event->counter_write(invalid) == -22 && !event->counter);
    assert(event->writable(maximum) && event->counter_write(maximum - 1) == 8);
    assert(event->writable() && !event->writable(2) && event->counter_write(2) == -11);
    assert(event->counter_write(1) == 8 && !event->writable() && event->counter_write(1) == -11);
    assert(event->writable(0) && event->counter_write(0) == 8 && event->counter == maximum);
    assert(event->counter_read(value) == 8 && value == maximum && event->counter == 0);
    assert(event->counter_write(0) == 8 && !event->readable());
    auto* file = table.pin(3);
    assert(file && table.close_all() == 0 && !closes);
    assert(table.unpin(*file) == 0 && closes == 1);
    std::puts("MWH_EVENTFD_HOST flags_counter_bounds_and_type_isolation PASS");
}

static void pinned_semaphore() {
    linux_descriptors table{};
    table.init(close_file);
    assert(!table.pin(256) && !table.pin(3) && table.eventfd(2, semaphore) == 3);
    const auto generation = table.generation(3);
    auto* held = table.pin(3);
    assert(held && held->semaphore && held->references == 2 && table.dup(3) == 4);
    linux_descriptors foreign{};
    assert(foreign.unpin(*held) == -22 && held->references == 3);
    u64 value = 0;
    assert(table.get(4)->counter_read(value) == 8 && value == 1 && held->counter == 1);
    assert(table.close(3) == 0 && !table.pin(3) && table.eventfd(7, 0) == 3);
    auto* fresh = table.get(3);
    assert(table.generation(3) != generation && fresh != held && fresh->identity != held->identity);
    assert(table.dup2(3, 4) == 4 && held->references == 1 && table.get(4) == fresh);
    assert(held->counter_read(value) == 8 && value == 1 && held->counter_read(value) == -11);
    assert(!held->readable() && fresh->counter == 7 && !fresh->semaphore);
    assert(table.unpin(*fresh) == -22 && fresh->references == 2);
    assert(table.close_all() == 0 && held->references == 1 && held->counter_write(3) == 8);
    assert(held->counter_read(value) == 8 && value == 1 && held->counter == 2);
    assert(table.unpin(*held) == 0);
    std::puts("MWH_EVENTFD_HOST semaphore_pin_replacement_and_last_close PASS");
}

static void capacity() {
    linux_descriptors table{};
    table.init(close_file);
    assert(table.close_all() == 0);
    for (u32 fd = 0; fd < 256; ++fd) assert(table.eventfd(fd, 0) == fd);
    assert(table.eventfd(1, 0) == -24);
    auto* held = table.get(0);
    for (u32 i = 0; i < 256; ++i) assert(table.pin(0) == held);
    assert(!table.pin(1) && held->references == 257 && table.get(1)->references == 1);
    // A free slot can still alias an existing object while every description is busy.
    assert(table.close(0) == 0 && table.eventfd(4, 0) == -23 && !table.get(0));
    assert(table.dup(1) == 0 && table.close(0) == 0);
    for (u32 i = 1; i < 256; ++i) assert(table.unpin(*held) == 0);
    assert(held->references == 1 && table.eventfd(4, 0) == -23 && table.unpin(*held) == 0);
    assert(table.eventfd(4, 0) == 0 && table.get(0)->counter == 4);
    for (u32 fd = 0; fd < 256; ++fd) assert(table.pin(fd) == table.get(fd));
    for (u32 fd = 0; fd < 256; ++fd) assert(table.unpin(*table.get(fd)) == 0);
    assert(table.close_all() == 0 && closes == 1);
    std::puts("MWH_EVENTFD_HOST descriptor_and_pin_budget_recovery PASS");
}

int main() {
    counter_and_flags();
    pinned_semaphore();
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
    with tempfile.TemporaryDirectory(prefix='xos_mwh_eventfd_') as temporary:
        executable = Path(temporary) / 'probe'
        command = compiler + ['-std=c++20', '-O1', '-g', '-Wall', '-Wextra', '-Werror', '-UNDEBUG',
                              '-I', str(root / 'src/shared/include'), '-I', str(root / 'src/user/mwh')]
        if args.sanitize:
            command += ['-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-fno-omit-frame-pointer']
        subprocess.run(command + ['-x', 'c++', '-', '-o', str(executable)], input=fixture, text=True,
                       check=True, timeout=60)
        subprocess.run([str(executable)], check=True, timeout=60)


if __name__ == '__main__':
    main()
