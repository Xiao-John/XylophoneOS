#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Exercise AF_UNIX packet boundaries, truncation and rights against MWH production headers."""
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
#include <cstdlib>
#include <cstring>
#include "linux_message.hpp"
using namespace xos;
constexpr u32 peek = 2, ctrunc = 8, truncated = 0x20, dontwait = 0x40, cloexec = 0x40000000;
static u64 fault;
static u64 addr(const void* p) { return reinterpret_cast<u64>(p); }
static i64 copy_target(u64 address, void* data, u64 size, bool write) {
    assert(address >= 4096 && size && size <= 4096);
    if (address == fault) --size;
    if (write) std::memcpy(reinterpret_cast<void*>(address), data, size);
    else std::memcpy(data, reinterpret_cast<const void*>(address), size);
    return size;
}

struct message {
    u8 data[4096]{};
    u64 vectors[4]{};
    struct { u64 length; i32 level, type, first, second; } control{24, 1, 1, 5, 5};
    u64 header[7]{0, 0, addr(vectors), 2, addr(&control), 0, 0};

    u64 prepare(u64 size, u64 space) {
        const u64 first = size / 2;
        vectors[0] = addr(data); vectors[1] = first;
        vectors[2] = addr(data + first); vectors[3] = size - first;
        header[5] = space;
        header[6] = 0;
        return addr(header);
    }
};
static_assert(sizeof(message::control) == 24 && sizeof(message::header) == 56);

struct scenario {
    mwh::linux_descriptors table{};
    message tx{}, rx{};
    scenario() {
        table.init([](u32) -> i64 { std::abort(); });
        i32 fds[2]{};
        assert(!table.socketpair(1, 5 | 0x80800, 0, addr(fds), copy_target) && fds[0] == 3 && fds[1] == 4);
        assert(table.get(3)->is_seqpacket() && table.fcntl(3, 3, 0) == 0x802 && table.fcntl(4, 1, 0) == 1);
        assert(table.eventfd(7, 0) == 5);
    }
    ~scenario() { assert(!table.close_all()); }
    i64 run(u32 fd, bool write, u64 address, u32 flags) {
        mwh::linux_message op{};
        i64 result = op.load(table, address, write, flags, copy_target);
        if (!result) result = op.transfer(table, *table.get(fd), copy_target);
        op.clear(table);
        return result;
    }
    i64 send(u32 size, bool attached = false) { return run(3, true, tx.prepare(size, attached ? 24 : 0), dontwait); }
    i64 receive(u32 size, u32 flags = 0, u32 space = 24) {
        return run(4, false, rx.prepare(size, space), flags | dontwait);
    }
};

static void record_boundaries() {
    scenario s;
    std::memcpy(s.tx.data, "abcdefg", 7);
    assert(s.send(7) == 7);
    std::memcpy(s.tx.data, "XY", 2);
    assert(s.send(2) == 2);
    assert(s.receive(3, peek) == 3 && s.rx.header[6] == truncated && !std::memcmp(s.rx.data, "abc", 3));
    assert(s.receive(0, peek | truncated) == 7 && s.rx.header[6] == truncated);
    assert(s.receive(1, truncated) == 7 && s.rx.header[6] == truncated && s.rx.data[0] == 'a');
    assert(s.receive(32, truncated) == 2 && !s.rx.header[6] && !std::memcmp(s.rx.data, "XY", 2));
    assert(s.receive(1) == -11);
    assert(s.send(2) == 2 && s.receive(0) == 0 && s.rx.header[6] == truncated && s.receive(1) == -11);
    assert(s.send(2) == 2);
    auto& peer = *s.table.get(4);
    assert(peer.socket_read(addr(s.rx.data), 1, peek | truncated, copy_target) == 2);
    assert(peer.socket_read(addr(s.rx.data), 1, 0, copy_target) == 1 && !peer.socket_has_packet());
    std::puts("MWH_SEQPACKET_HOST peek_truncation_original_length_and_tail_discard PASS");
}

static void empty_and_shutdown() {
    scenario s;
    auto& t = s.table;
    auto& peer = *t.get(4);
    assert(s.receive(0) == -11 && !peer.socket_has_packet());
    assert(!s.send(0, true) && peer.socket_has_packet() && !peer.socket_packet_size());
    assert((peer.socket_ready() & 1) && t.get(5)->references == 3);
    assert(!s.receive(0, peek | cloexec) && s.rx.header[5] == 24 && s.rx.header[6] == cloexec);
    assert(s.rx.control.first == 6 && s.rx.control.second == 7);
    assert(t.fcntl(6, 1, 0) == 1 && t.get(7) == t.get(5) && t.get(5)->references == 5);
    assert(!s.receive(1, 0, 0) && !s.rx.header[5] && s.rx.header[6] == ctrunc);
    assert(!peer.socket_has_packet() && !(peer.socket_ready() & 1) && t.get(5)->references == 3);
    assert(!s.send(0) && s.send(5, true) == 5 && !t.get(3)->shutdown(1) && s.send(0) == -32);
    assert(!s.receive(8) && !s.rx.header[6] && peer.socket_packet_size() == 5);
    assert(s.receive(0, truncated, 20) == 5 && s.rx.header[6] == (truncated | ctrunc) && !s.rx.header[5]);
    assert(!peer.socket_has_packet() && (peer.socket_ready() & 0x2001) == 0x2001);
    assert(!s.receive(8) && !s.rx.header[6] && !s.rx.header[5]);
    assert(peer.socket_write(addr(s.tx.data), 1, 0, copy_target) == 1);
    assert(t.get(3)->socket_read(addr(s.rx.data), 1, 0, copy_target) == 1);
    std::puts("MWH_SEQPACKET_HOST empty_record_rights_half_close_and_eof PASS");
}

static void admission_and_wrap() {
    scenario s;
    auto& t = s.table;
    auto& peer = *t.get(4);
    for (u32 i = 0; i < 2048; ++i) s.tx.data[i] = static_cast<u8>(i * 31);
    assert(s.send(2049, true) == -90 && s.send(4096) == -90 && !peer.socket_has_packet());
    assert(t.get(5)->references == 1 && s.send(2048) == 2048 && s.send(1) == -11);
    assert(s.receive(4096) == 2048 && !std::memcmp(s.tx.data, s.rx.data, 2048));

    assert(s.send(2040) == 2040 && s.send(7) == 7);
    mwh::linux_message blocked{};
    assert(!blocked.load(t, s.tx.prepare(9, 24), true, 0, copy_target));
    assert(blocked.length() == 9 && blocked.has_rights());
    assert(blocked.transfer(t, *t.get(3), copy_target) == -11 && blocked.has_rights());
    assert(s.receive(2040) == 2040 && !std::memcmp(s.tx.data, s.rx.data, 2040));
    // The nine-byte record starts at physical offset 2047 in the ring.
    assert(blocked.transfer(t, *t.get(3), copy_target) == 9 && !blocked.has_rights());
    blocked.clear(t);
    assert(s.receive(32) == 7 && !s.rx.header[5]);
    assert(s.receive(32) == 9 && !std::memcmp(s.rx.data, s.tx.data, 9) && s.rx.header[5] == 24);
    assert(!peer.socket_has_packet() && t.get(6) == t.get(5) && t.get(7) == t.get(5));
    std::puts("MWH_SEQPACKET_HOST all_or_nothing_byte_admission_and_wrapped_record PASS");
}

static void copy_and_fd_faults() {
    scenario s;
    auto& t = s.table;
    fault = addr(s.tx.data + 3);
    assert(s.send(6, true) == -14 && !t.get(4)->socket_has_packet() && t.get(5)->references == 1);
    fault = 0;
    assert(s.send(6, true) == 6);
    const u64 failures[] = {addr(s.rx.data + 2), addr(&s.rx.control), addr(&s.rx.header[6])};
    for (const auto target : failures) {
        fault = target;
        assert(s.receive(4, truncated) == -14 && t.get(4)->socket_packet_size() == 6);
        assert(t.get(5)->references == 3 && !t.get(6));
    }
    fault = 0;
    for (u32 fd = 6; fd < 255; ++fd) assert(t.dup(1) == fd);
    assert(s.receive(4) == -24 && t.get(4)->socket_packet_size() == 6 && !t.get(255));
    assert(!t.close(10) && s.receive(4, truncated) == 6 && s.rx.header[6] == truncated);
    assert(s.rx.control.first == 10 && s.rx.control.second == 255 && s.receive(1) == -11);
    std::puts("MWH_SEQPACKET_HOST copy_faults_and_emfile_keep_whole_record PASS");
}

static void queue_rotation() {
    scenario s;
    auto& t = s.table;
    for (u32 turn = 0; turn < 19; ++turn) {
        for (u32 index = 0; index < 16; ++index) {
            const u32 size = (index + turn) % 7;
            s.tx.data[0] = static_cast<u8>(16 * turn + index);
            assert(s.send(size, index % 4 == 0) == size);
            if (index == 12) assert(s.send(1, true) == -105);
        }
        assert(!(t.get(3)->socket_ready() & 4) && s.send(0) == -11 && t.get(5)->references == 9);
        for (u32 index = 0; index < 16; ++index) {
            const u32 size = (index + turn) % 7;
            assert(t.get(4)->socket_has_packet() && t.get(4)->socket_packet_size() == size);
            assert(s.receive(7, 0, 0) == size && s.rx.header[6] == (index % 4 == 0 ? ctrunc : 0));
            if (size) assert(s.rx.data[0] == static_cast<u8>(16 * turn + index));
            assert(t.get(3)->socket_ready() & 4);
        }
        assert(s.receive(1) == -11 && t.get(5)->references == 1);
    }
    assert(!s.send(0, true) && !s.table.close(4) && t.get(5)->references == 1);
    std::puts("MWH_SEQPACKET_HOST sixteen_records_four_batches_rotation_and_cleanup PASS");
}

int main() {
    record_boundaries();
    empty_and_shutdown();
    admission_and_wrap();
    copy_and_fd_faults();
    queue_rotation();
}
'''


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--sanitize', action='store_true')
    args = parser.parse_args()
    compiler = shlex.split(os.environ.get('CXX', 'c++'))
    if not compiler:
        parser.error('CXX must name a compiler')
    with tempfile.TemporaryDirectory(prefix='xos_mwh_seqpacket_') as temporary:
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
