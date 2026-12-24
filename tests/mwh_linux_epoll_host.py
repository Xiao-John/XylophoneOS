#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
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
#include <initializer_list>
#include "linux_epoll.hpp"
#include "linux_poll.hpp"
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

static i64 copy_bytes(u64 address, void* buffer, u64 length, bool write) {
    auto* user = reinterpret_cast<void*>(address);
    if (write) std::memcpy(user, buffer, length);
    else std::memcpy(buffer, user, length);
    return length;
}

struct socket_scenario : scenario {
    socket_scenario() {
        u32 fds[2]{};
        assert(!table.socketpair(1, 1, 0, reinterpret_cast<u64>(fds), copy_bytes));
        assert(fds[0] == 5 && fds[1] == 6);
    }
    void transfer(u32 fd, bool write, u32 length = 1, bool peek = false) {
        u8 bytes[2048]{};
        auto& endpoint = *table.get(fd);
        const auto address = reinterpret_cast<u64>(bytes);
        const auto result = write ? endpoint.socket_write(address, length, 0, copy_bytes)
                                  : endpoint.socket_read(address, length, peek ? 2 : 0, copy_bytes);
        assert(result == length && result > 0);
        if (!peek) ep.socket_changed(endpoint, write);
        ep.prune();
    }
};

constexpr u32 read_bits = 0x041, write_bits = 0x304, read_hangup = 0x2000, hangup = 0x10;
static void mixed_poll_and_rotation() {
    socket_scenario s;
    assert(s.ctl(add, 4, read_hangup) == -22 && s.ctl(add, 5, 2) == -22);
    assert(!s.ctl(add, 4, input) && !s.ctl(add, 5, input, second));
    struct row { i32 fd; u16 events, revents; };
    static_assert(sizeof(row) == 8);
    row fds[] = {{5, read_bits | write_bits, 0}, {5, read_hangup, 0}, {5, 0, 0}, {4, input, 0}, {3, read_bits, 0}};
    mwh::linux_poll_wait poll{};
    assert(!poll.load(s.table, reinterpret_cast<u64>(fds), 5, copy_bytes));
    auto publish = [&] { return poll.publish(s.table, s.ep, copy_bytes); };
    assert(poll.ready(s.table, s.ep) && publish() == 1 && fds[0].revents == write_bits);
    s.transfer(6, true);
    s.write_counter(4, 1);
    assert(publish() == 3 && fds[0].revents == (read_bits | write_bits));
    assert(fds[3].revents == input && fds[4].revents == read_bits);
    u64 previous = 0;
    for (u32 i = 0; i < 4; ++i) {
        assert(s.take() == 1 && records[0].mask == input && records[0].data() != previous);
        previous = records[0].data();
        assert(previous == first || previous == second);
    }
    assert(!s.table.get(6)->shutdown(1));
    s.ep.prune();
    assert(publish() == 4 && fds[0].revents == (read_bits | write_bits));
    assert(fds[1].revents == read_hangup && !fds[2].revents);
    assert(!s.table.close(6));
    s.ep.prune();
    assert(publish() == 5 && fds[0].revents == (read_bits | write_bits | hangup));
    assert(fds[1].revents == (read_hangup | hangup) && fds[2].revents == hangup);
    assert(!s.table.close(5) && s.table.eventfd(0, 0) == 5);
    s.ep.prune();
    assert(publish() == 5 && fds[0].revents == 0x20 && fds[1].revents == 0x20 && fds[2].revents == 0x20);
    std::puts("MWH_EPOLL_HOST mixed_socket_eventfd_poll_and_level_rotation PASS");
}

static void stream_edges_and_rearm() {
    socket_scenario s;
    assert(!s.ctl(add, 5, edge | read_bits) && !s.ctl(add, 6, edge | write_bits, second));
    auto take_one = [&](u64 tag, u32 mask) {
        assert(s.take(2) == 1 && records[0].mask == mask && records[0].data() == tag);
        s.ep.prune();
        assert(!s.ep.ready(*s.table.get(3)) && !s.take());
    };
    take_one(second, write_bits);
    s.transfer(6, true);
    take_one(first, read_bits);
    s.transfer(6, true); // A second arrival while unread is another notification.
    take_one(first, read_bits);
    s.transfer(5, false, 1, true);
    assert(!s.take());
    s.transfer(5, false); // Reading one byte notifies the writer alone.
    take_one(second, write_bits);
    s.transfer(6, true, 2047);
    take_one(first, read_bits);
    s.transfer(5, false, 2048);
    take_one(second, write_bits);

    assert(!s.ctl(modify, 5, edge | once | input));
    s.transfer(6, true);
    assert(s.take(1, 0) == -14);
    s.ep.prune();
    take_one(first, input);
    s.transfer(6, true);
    assert(!s.take() && !s.ctl(modify, 5, edge | once | input, second));
    take_one(second, input);
    std::puts("MWH_EPOLL_HOST socket_peer_edges_peek_backpressure_and_rearm PASS");
}

static void socket_shutdown_aliases() {
    socket_scenario s;
    auto* peer = s.table.pin(6);
    assert(peer && s.table.dup(5) == 7 && s.table.dup(6) == 8);
    assert(!s.ctl(add, 5, edge | read_hangup) && !s.ctl(add, 7, edge, second) && !s.take());
    assert(!peer->shutdown(1));
    s.ep.prune();
    assert(s.take(2) == 1 && records[0].data() == first && records[0].mask == read_hangup);
    assert(!s.table.close(6) && s.table.eventfd(0, 0) == 6);
    s.ep.prune();
    assert(!s.take() && !s.table.close(8));
    s.ep.prune();
    assert(!s.take() && !s.table.unpin(*peer));
    s.ep.prune();
    assert(s.take(2) == 2 && records[0].data() != records[1].data());
    for (const auto& event : records)
        assert(event.mask == (event.data() == first ? read_hangup | hangup : hangup));
    s.ep.prune();
    assert(!s.take());
    std::puts("MWH_EPOLL_HOST socket_half_close_last_alias_pin_and_unconditional_hup PASS");
}

struct pipe_scenario : socket_scenario {
    pipe_scenario() {
        u32 fds[2]{};
        assert(!table.pipe(0, reinterpret_cast<u64>(fds), copy_bytes));
        assert(fds[0] == 7 && fds[1] == 8);
    }
    void move_bytes(bool write, u32 length = 1) {
        u8 bytes[4096]{};
        auto& endpoint = *table.get(write ? 8 : 7);
        assert(endpoint.pipe_transfer(write, reinterpret_cast<u64>(bytes), length, copy_bytes) == length);
        ep.pipe_changed(endpoint, write);
        ep.prune();
    }
};

static void pipe_mixed_levels() {
    pipe_scenario s;
    assert(!s.ctl(add, 4, input, 4) && !s.ctl(add, 5, input, 5) && !s.ctl(add, 7, input, 7));
    struct row { i32 fd; u16 events, revents; };
    row fds[] = {{7, read_bits, 0}, {7, 0, 0}, {8, write_bits, 0}, {4, input, 0}, {5, input, 0}, {3, input, 0}};
    mwh::linux_poll_wait poll{};
    assert(!poll.load(s.table, reinterpret_cast<u64>(fds), 6, copy_bytes));
    auto publish = [&] { return poll.publish(s.table, s.ep, copy_bytes); };
    assert(publish() == 1 && fds[2].revents == 0x104);
    s.write_counter(4, 1);
    s.transfer(6, true);
    s.move_bytes(true);
    assert(publish() == 5 && fds[0].revents == read_bits && !fds[1].revents);
    for (u32 tag : {4u, 5u, 7u, 4u, 5u, 7u})
        assert(s.take() == 1 && records[0].data() == tag && records[0].mask == input);
    assert(!s.ctl(remove_watch, 4) && !s.ctl(remove_watch, 5));
    auto* writer = s.table.pin(8);
    assert(writer && !s.table.close(8) && s.table.eventfd(1, 0) == 8);
    s.ep.prune();
    assert(publish() == 5 && fds[2].revents == 0x20 && !fds[1].revents);
    assert(!s.table.unpin(*writer));
    s.ep.prune();
    assert(publish() == 6 && fds[0].revents == (read_bits | hangup) && fds[1].revents == hangup);
    assert(s.take() == 1 && records[0].mask == (input | hangup));
    s.move_bytes(false);
    assert(s.take() == 1 && records[0].mask == hangup);
    assert(!s.table.close(7) && s.table.eventfd(1, 0) == 7);
    s.ep.prune();
    assert(!s.take() && !s.ctl(add, 7, input, second) && s.take() == 1 && records[0].data() == second);
    std::puts("MWH_EPOLL_HOST pipe_socket_counter_rotation_hup_pin_and_reuse PASS");
}

static void pipe_edges_and_error() {
    pipe_scenario s;
    assert(!s.ctl(add, 7, edge | read_bits) && !s.ctl(add, 8, edge | 0x104, second));
    auto take = [&](u64 tag, u32 mask) {
        assert(s.take(2) == 1 && records[0].mask == mask && records[0].data() == tag);
        s.ep.prune();
        assert(!s.take());
    };
    take(second, 0x104);
    s.move_bytes(true);
    take(first, read_bits);
    s.move_bytes(true, 4095);
    take(first, read_bits);
    s.move_bytes(false);
    take(second, 0x104);
    s.move_bytes(false, 4095);
    assert(!s.take() && !s.ctl(modify, 7, edge | once | input));
    s.move_bytes(true);
    take(first, input);
    s.move_bytes(true);
    assert(!s.take() && !s.ctl(modify, 7, edge | once | input));
    take(first, input);
    assert(!s.ctl(modify, 8, edge, second) && s.table.dup(7) == 9 && !s.table.close(7));
    s.ep.prune();
    assert(!s.take() && !s.table.close(9));
    s.ep.prune();
    take(second, 8); // ERR is unconditional even for an empty interest mask.
    std::puts("MWH_EPOLL_HOST pipe_edges_full_to_writable_oneshot_last_reader_error PASS");
}

int main() {
    control_and_rotation();
    edge_and_rearm();
    copy_failures();
    identity_and_pins();
    capacity();
    mixed_poll_and_rotation();
    stream_edges_and_rearm();
    socket_shutdown_aliases();
    pipe_mixed_levels();
    pipe_edges_and_error();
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
