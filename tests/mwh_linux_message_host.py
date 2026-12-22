#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Exercise Linux x86-64 message records and SCM_RIGHTS against the production MWH broker headers."""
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
#include "linux_message.hpp"
using namespace xos;
using mwh::linux_message;

constexpr u32 peek = 2, ctrunc = 8, dontwait = 0x40, nosignal = 0x4000, cloexec = 0x40000000;
static u64 fault;
static u32 closes;
static u64 address(const void* pointer) { return reinterpret_cast<u64>(pointer); }
static i64 copy_target(u64 remote, void* local, u64 length, bool write) {
    assert(length && length <= 4096);
    if (remote < 4096 || remote >= (u64{1} << 47)) return -3;
    if (remote == fault) --length;
    if (write) std::memcpy(reinterpret_cast<void*>(remote), local, length);
    else std::memcpy(local, reinterpret_cast<const void*>(remote), length);
    return length;
}

// Independent 64-bit Linux ABI records. The padding is outside the output fields.
struct header {
    u64 name;
    u32 name_length, pad;
    u64 vectors, count, control, capacity;
    u32 flags, tail;
};
struct segment { u64 pointer, size; };
struct ancillary { u64 length; i32 level, type; i32 fds[8]; };
static_assert(sizeof(header) == 56 && sizeof(segment) == 16 && sizeof(ancillary) == 48);

struct packet {
    header h{};
    segment vectors[8]{};
    ancillary control{};
    u8 data[4096]{};
    explicit packet(u32 length = 8) {
        h = {0, 0, 43, address(vectors), 1, address(&control), sizeof(control), 97, 71};
        vectors[0] = {address(data), length};
    }
    void attach(u32 count) {
        control = {16 + u64{4} * count, 1, 1, {}};
        h.capacity = (control.length + 7) & ~u64{7};
        for (u32 i = 0; i < count && i < 8; ++i) control.fds[i] = i % 2 ? 6 : 5;
    }
    void split() {
        h.count = 8;
        for (u32 i = 0; i < 8; ++i) vectors[i] = {address(data + i), 1};
    }
};

struct scenario {
    mwh::linux_descriptors table{};
    scenario() {
        closes = 0;
        table.init([](u32 handle) -> i64 { assert(handle == 17); ++closes; return 0; });
        i32 fds[2]{};
        assert(!table.socketpair(1, 1, 0, address(fds), copy_target) && fds[0] == 3 && fds[1] == 4);
        assert(table.open(17, 100, 0) == 5 && table.eventfd(7, 0) == 6);
    }
    ~scenario() { assert(!table.close_all() && closes == 1); }
    i64 run(packet& msg, bool write, u32 flags = 0, u32 endpoint = 0) {
        linux_message op{};
        auto result = op.load(table, address(&msg.h), write, flags, copy_target);
        if (!result) result = op.transfer(table, *table.get(endpoint ? endpoint : (write ? 3 : 4)), copy_target);
        op.clear(table);
        return result;
    }
};

static void malformed() {
    scenario s;
    packet msg;
    msg.attach(2);
    assert(s.run(msg, true, peek) == -95 && s.run(msg, false, nosignal) == -95);
    msg.h.count = 9;
    assert(s.run(msg, false) == -90);
    msg.h.count = 1;
    msg.vectors[0].size = 4097;
    assert(s.run(msg, true) == -90);
    msg.vectors[0] = {~u64{0} - 2, 8};
    assert(s.run(msg, false) == -14);
    msg.vectors[0] = {address(msg.data), 0};
    assert(s.run(msg, true) == -22);
    msg.vectors[0].size = 8;
    msg.control.length = 19;
    assert(s.run(msg, true) == -22);
    msg.control.length = 28;
    assert(s.run(msg, true) == -22);
    msg.attach(9);
    assert(s.run(msg, true) == -90);
    msg.attach(2);
    msg.control.level = 7;
    assert(s.run(msg, true) == -95);
    msg.control.level = 1;
    msg.control.fds[1] = -1;
    assert(s.run(msg, true) == -9);
    assert(s.table.epoll(0) == 7);
    const i32 unsupported[] = {0, 3, 7};
    for (auto fd : unsupported) {
        msg.control.fds[1] = fd;
        assert(s.run(msg, true) == -95);
    }
    assert(s.table.get(5)->references == 1 && s.run(msg, false, dontwait) == -11);
    std::puts("MWH_MESSAGE_HOST wire_bounds_bad_control_and_atomic_admission PASS");
}

static void iovec_address_limit() {
    scenario s;
    auto& t = s.table;
    packet msg(1);
    msg.attach(2);
    linux_message op{};
    constexpr u64 end = u64{1} << 47;
    const segment invalid[] = {{end, 1}, {end - 1, 2}};
    for (auto part : invalid) {
        msg.vectors[0] = part;
        assert(op.load(t, address(&msg.h), true, 0, copy_target) == -14);
        assert(t.get(5)->references == 1 && t.get(6)->references == 1);
        assert(op.load(t, address(&msg.h), false, 0, copy_target) == -14);
    }
    // Ending exactly at the exclusive ceiling is valid. Mapping checks
    // belong to the later transfer, which need not touch a zero-sized iov.
    msg.vectors[0] = {end - 1, 1};
    assert(!op.load(t, address(&msg.h), true, 0, copy_target));
    op.clear(t);
    msg.h.capacity = 0;
    msg.vectors[0] = {end, 0};
    assert(!s.run(msg, true) && !s.run(msg, false));
    assert(t.get(5)->references == 1 && t.get(6)->references == 1);
    std::puts("MWH_MESSAGE_HOST iovec_user_limit_before_holding_rights PASS");
}

static void blocked_and_peek() {
    scenario s;
    auto& t = s.table;
    auto* file = t.get(5);
    auto* event = t.get(6);
    packet send(4096);
    send.h.capacity = 0;
    assert(s.run(send, true) == 2048);
    send.split();
    send.attach(2);
    linux_message blocked{};
    assert(!blocked.load(t, address(&send.h), true, nosignal, copy_target));
    assert(blocked.transfer(t, *t.get(3), copy_target) == -11);
    // A sibling can rewrite the metadata and reuse both slots while this call sleeps.
    send.h = {};
    send.vectors[0] = {1, 1};
    send.control.fds[0] = -1;
    std::memcpy(send.data, "abcdefgh", 8);
    assert(!t.close(5) && !t.close(6) && !closes && t.eventfd(99, 0) == 5);
    packet drain(4096);
    assert(s.run(drain, false) == 2048 && !drain.h.capacity);
    assert(blocked.transfer(t, *t.get(3), copy_target) == 8);
    blocked.clear(t);
    assert(file->references == 1 && event->references == 1);

    packet view(3);
    assert(s.run(view, false, peek | dontwait | cloexec) == 3 && !std::memcmp(view.data, "abc", 3));
    assert(view.h.flags == cloexec && view.h.capacity == 24 && view.control.length == 24);
    assert(view.control.level == 1 && view.control.type == 1 && view.h.pad == 43 && view.h.tail == 71);
    assert(view.control.fds[0] == 6 && view.control.fds[1] == 7 && t.get(6) == file && t.get(7) == event);
    assert(t.fcntl(6, 1, 0) == 1 && t.fcntl(7, 1, 0) == 1 && t.seek(6, 41, 0) == 41);
    packet receive(4);
    assert(s.run(receive, false, dontwait) == 4 && !std::memcmp(receive.data, "abcd", 4));
    assert(!receive.h.flags && receive.control.fds[0] == 8 && receive.control.fds[1] == 9);
    assert(!t.fcntl(8, 1, 0) && !t.fcntl(9, 1, 0) && t.seek(8, 0, 1) == 41);
    assert(t.get(9)->counter_write(1) == 8 && t.get(7)->counter == 8 && t.get(5)->counter == 99);
    packet rest;
    assert(s.run(rest, false) == 4 && !std::memcmp(rest.data, "efgh", 4) && !rest.h.capacity && !rest.h.flags);
    assert(file->references == 2 && event->references == 2);
    std::puts("MWH_MESSAGE_HOST blocked_metadata_reuse_peek_cloexec_and_shared_objects PASS");
}

static void transactional_faults() {
    scenario s;
    auto& t = s.table;
    packet send;
    send.attach(2);
    send.split();
    fault = address(send.data + 7);
    assert(s.run(send, true) == -14 && t.get(5)->references == 1);
    fault = 0;
    packet receive;
    receive.split();
    assert(s.run(receive, false) == -11 && s.run(send, true) == 8);
    const u64 failures[] = {address(receive.data + 7), address(&receive.control),
                            address(&receive.h.capacity), address(&receive.h.flags)};
    for (auto destination : failures) {
        receive.h.capacity = sizeof(receive.control);
        fault = destination;
        assert(s.run(receive, false) == -14 && !t.get(7) && t.get(5)->references == 2);
    }
    fault = 0;
    for (u32 fd = 7; fd < 256; ++fd) assert(t.dup(1) == fd);
    receive.data[0] = 75;
    assert(s.run(receive, false, peek) == -24 && receive.data[0] == 75);
    assert(!t.close(11) && s.run(receive, false) == -24 && !t.get(11) && receive.data[0] == 75);
    assert(!t.close(29) && s.run(receive, false) == 8 && !receive.data[0]);
    assert(receive.control.fds[0] == 11 && receive.control.fds[1] == 29);
    assert(t.get(11) == t.get(5) && t.get(29) == t.get(6) && s.run(receive, false) == -11);
    std::puts("MWH_MESSAGE_HOST payload_and_header_faults_emfile_keep_batch PASS");
}

static void control_space() {
    scenario s;
    auto& t = s.table;
    packet send, receive;
    send.attach(8);
    send.split();
    receive.split();
    for (u32 i = 0; i < 8; ++i) send.control.fds[i] = 6;
    assert(s.run(send, true) == 8 && t.get(6)->references == 9);
    receive.h.capacity = 44; // Seven would fit. Never install a prefix.
    assert(s.run(receive, false, peek | cloexec) == 8);
    assert(receive.h.flags == (ctrunc | cloexec) && !receive.h.capacity && !t.get(7));
    receive.h.capacity = 48;
    assert(s.run(receive, false) == 8 && receive.h.capacity == 48 && !receive.h.flags);
    for (i32 i = 0; i < 8; ++i) {
        assert(receive.control.fds[i] == 7 + i && t.get(7 + i) == t.get(6));
        assert(!t.close(7 + i));
    }
    assert(t.get(6)->references == 1);
    send.attach(2);
    receive.h.capacity = 20;
    assert(s.run(send, true) == 8 && s.run(receive, false) == 8);
    assert(receive.h.flags == ctrunc && !receive.h.capacity && !t.get(7) && t.get(5)->references == 1);
    send.attach(1);
    for (u32 size = 20; size <= 24; size += 4) {
        receive.h.capacity = size;
        assert(s.run(send, true) == 8 && s.run(receive, false) == 8);
        assert(receive.h.capacity == size && receive.control.length == 20 && receive.control.fds[0] == 7);
        assert(!t.close(7));
    }
    std::puts("MWH_MESSAGE_HOST eight_aliases_unpadded_length_and_whole_batch_ctrunc PASS");
}

static void batch_boundaries() {
    scenario s;
    auto& t = s.table;
    packet send(1), receive;
    send.attach(2);
    for (u32 cycle = 0; cycle < 9; ++cycle) {
        for (u32 i = 0; i < 4; ++i) assert(s.run(send, true) == 1 && s.run(send, true, 0, 4) == 1);
        assert(s.run(send, true) == -105 && t.get(5)->references == 9);
        for (u32 i = 0; i < 4; ++i) {
            assert(t.get(4)->socket_read(address(receive.data), 8, 0, copy_target) == 1);
            receive.h.capacity = 0;
            assert(s.run(receive, false, 0, 3) == 1 && receive.h.flags == ctrunc);
        }
        assert(t.get(5)->references == 1 && t.get(6)->references == 1);
    }

    struct single { u64 length; i32 level, type, fd, pad; };
    single controls[] = {{20, 1, 1, 5, 0}, {20, 1, 1, 6, 0}};
    assert(t.get(3)->socket_write(address(send.data), 2, 0, copy_target) == 2);
    send.h.control = address(controls);
    send.h.capacity = sizeof(controls);
    assert(s.run(send, true) == 1);
    receive.vectors[0].size = 2;
    receive.h.capacity = 48;
    assert(s.run(receive, false) == 2 && !receive.h.capacity && !receive.h.flags);
    receive.h.capacity = 48;
    assert(s.run(receive, false) == 1 && receive.h.capacity == 24);
    assert(t.get(receive.control.fds[0]) == t.get(5) && t.get(receive.control.fds[1]) == t.get(6));
    assert(s.run(send, true) == 1 && !t.close(5) && !t.close(7) && !closes);
    assert(!t.close(4) && closes == 1);
    std::puts("MWH_MESSAGE_HOST duplex_batch_limits_read_discard_and_last_close PASS");
}

int main() {
    malformed();
    iovec_address_limit();
    blocked_and_peek();
    transactional_faults();
    control_space();
    batch_boundaries();
}
'''


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--sanitize', action='store_true')
    args = parser.parse_args()
    compiler = shlex.split(os.environ.get('CXX', 'c++'))
    if not compiler:
        parser.error('CXX must name a compiler')
    with tempfile.TemporaryDirectory(prefix='xos_mwh_message_') as temporary:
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
