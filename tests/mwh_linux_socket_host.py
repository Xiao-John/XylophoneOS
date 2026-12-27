#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Exercise production MWH local stream sockets, descriptor lifetimes and user copies."""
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
#include "linux_descriptors.hpp"
#include "linux_socket.hpp"
#include "linux_display.hpp"
namespace xos::mwh::x11_bridge {
i64 open() { return 0; }
void close() {}
}
using namespace xos;

constexpr u32 stream = 1, nonblock = 0x800, cloexec = 0x80000;
constexpr u32 peek = 2, dontwait = 0x40, nosignal = 0x4000;
constexpr u32 input = 0x41, output = 0x304, hangup = 0x10, read_hangup = 0x2000;
constexpr u64 base = 0x50000000, source = base + 16, destination = source + 4096;
static u8 bytes[16 + 2 * 4096];
static auto* const sent = bytes + (source - base);
static auto* const received = bytes + (destination - base);
static u64 available = sizeof(bytes), copies;

// A finite mapping can end in the middle of a descriptor pair or a ring segment.
static i64 copy_target(u64 address, void* buffer, u64 length, bool write) {
    ++copies;
    if (address < base || address - base >= available) return -3;
    const u64 offset = address - base;
    if (length > available - offset) length = available - offset;
    if (write) std::memcpy(bytes + offset, buffer, length);
    else std::memcpy(buffer, bytes + offset, length);
    return length;
}

struct scenario {
    mwh::linux_descriptors table{};
    scenario() { table.init([](u32) -> i64 { std::abort(); }); }
    ~scenario() { assert(!table.close_all()); }
    i64 pair(u32 first, u32 second, u32 flags = 0) {
        std::memset(bytes, 0xff, 8);
        copies = 0;
        const auto result = table.socketpair(1, stream | flags, 0, base, copy_target);
        if (!result) {
            u32 fds[2];
            std::memcpy(fds, bytes, sizeof(fds));
            assert(copies == 1 && fds[0] == first && fds[1] == second);
            assert(table.get(first)->socket_peer(*table.get(second)));
            assert(table.get(first)->identity != table.get(second)->identity);
        }
        return result;
    }
};

static void flags_and_errors() {
    scenario s;
    auto& t = s.table;
    assert(t.socketpair(2, stream, 0, base, copy_target) == -97);
    assert(t.socketpair(1, 2, 0, base, copy_target) == -94);
    assert(t.socketpair(1, stream | 0x100, 0, base, copy_target) == -22);
    assert(t.socketpair(1, stream, 1, base, copy_target) == -93);
    assert(t.socketpair(1, stream, 0, 1, copy_target) == -14);
    assert(t.get(0)->shutdown(0) == -88 && t.get(0)->socket_read(destination, 1, 0, copy_target) == -88);
    assert(!s.pair(3, 4, nonblock | cloexec) && t.dup(3) == 5);
    for (u32 fd = 3; fd <= 4; ++fd) {
        assert(t.fcntl(fd, 1, 0) == 1 && t.fcntl(fd, 3, 0) == (nonblock | 2));
        assert(t.get(fd)->is_socket() && t.get(fd)->socket_ready() == output && t.seek(fd, 0, 0) == -29);
    }
    assert(!t.fcntl(5, 1, 0) && !t.fcntl(5, 4, 0));
    assert(t.fcntl(3, 3, 0) == 2 && t.fcntl(4, 3, 0) == (nonblock | 2));
    auto& a = *t.get(3);
    assert(a.shutdown(3) == -22 && a.socket_read(destination, 1, nosignal, copy_target) == -95);
    assert(a.socket_write(source, 1, peek, copy_target) == -95);
    copies = 0;
    assert(a.socket_read(0, 0, 0, copy_target) == 0 && a.socket_write(0, 0, 0, copy_target) == 0 && !copies);
    assert(a.socket_read(destination, 1, dontwait, copy_target) == -11);
    std::puts("MWH_SOCKET_HOST pair_flags_isolation_and_errors PASS");
}

static void stream_and_faults() {
    scenario s;
    assert(!s.pair(3, 4));
    auto& a = *s.table.get(3);
    auto& b = *s.table.get(4);
    assert(a.socket_write(1, 32, 0, copy_target) == -14 && b.socket_ready() == output);
    assert(a.socket_write(source, 1600, dontwait | nosignal, copy_target) == 1600);
    assert(b.socket_read(1, 20, 0, copy_target) == -14);
    assert(b.socket_read(destination, 900, 0, copy_target) == 900 && !std::memcmp(received, sent, 900));

    // 700 bytes remain. Appending 1348 crosses the ring boundary after 448.
    available = source - base + 1600 + 1347;
    copies = 0;
    assert(a.socket_write(source + 1600, 1600, 0, copy_target) == -14 && copies == 2);
    available = sizeof(bytes);
    assert(b.socket_read(destination, 4096, peek | dontwait, copy_target) == 700);
    assert(!std::memcmp(received, sent + 900, 700));
    assert(a.socket_write(source + 1600, 1600, 0, copy_target) == 1348);
    assert(!a.socket_ready() && b.socket_ready() == (input | output));
    assert(a.socket_write(source, 1, dontwait, copy_target) == -11);
    assert(b.socket_write(source + 1900, 2100, 0, copy_target) == 2048);
    assert(a.socket_ready() == input && b.socket_ready() == input);

    available = destination - base + 2047;
    copies = 0;
    assert(b.socket_read(destination, 4096, 0, copy_target) == -14 && copies == 2);
    available = sizeof(bytes);
    assert(a.socket_write(source, 1, 0, copy_target) == -11);
    assert(b.socket_read(destination, 4096, peek, copy_target) == 2048 && !std::memcmp(received, sent + 900, 2048));
    std::memset(received, 0, 2048);
    assert(b.socket_read(destination, 4096, 0, copy_target) == 2048 && !std::memcmp(received, sent + 900, 2048));
    assert(b.socket_read(destination, 1, 0, copy_target) == -11);
    assert(a.socket_read(destination, 4096, 0, copy_target) == 2048 && !std::memcmp(received, sent + 1900, 2048));
    assert(a.socket_ready() == output && b.socket_ready() == output);
    std::puts("MWH_SOCKET_HOST duplex_short_io_wrap_peek_and_copy_faults PASS");
}

static void shutdown_and_lifetime() {
    scenario s;
    auto& t = s.table;
    assert(!s.pair(3, 4) && t.dup(3) == 5);
    auto& a = *t.get(3);
    auto& b = *t.get(4);
    assert(!a.socket_peer(*t.get(5)) && b.socket_peer(*t.get(5)));
    assert(a.socket_write(source, 7, 0, copy_target) == 7);
    assert(!t.get(5)->shutdown(1) && !a.shutdown(1));
    assert(a.socket_ready() == output && b.socket_ready() == (input | read_hangup | output));
    assert(a.socket_write(source, 1, nosignal, copy_target) == -32);
    assert(b.socket_read(destination, 32, peek, copy_target) == 7);
    assert(b.socket_read(destination, 32, 0, copy_target) == 7 && !std::memcmp(received, sent, 7));
    assert(!b.socket_read(destination, 1, 0, copy_target));
    assert(b.socket_write(source, 9, 0, copy_target) == 9 && !a.shutdown(0));
    assert(b.socket_write(source, 1, 0, copy_target) == -32);
    assert(a.socket_read(destination, 32, 0, copy_target) == 9 && !a.socket_read(destination, 1, 0, copy_target));
    assert(!b.shutdown(2) && b.socket_ready() == (input | read_hangup | output | hangup));

    assert(!t.close(3) && !t.close(4) && !t.close(5) && !s.pair(3, 4));
    const auto generation = t.generation(3);
    auto* held = t.pin(3);
    assert(held && held->socket_read(destination, 1, 0, copy_target) == -11);
    assert(t.dup(3) == 5 && !t.close(3) && !s.pair(3, 6));
    assert(t.generation(3) != generation && !held->socket_peer(*t.get(6)));
    assert(t.dup2(3, 5) == 5 && held->references == 1 && t.get(4)->socket_ready() == output);
    assert(t.get(4)->socket_write(source, 1, 0, copy_target) == 1);
    assert(t.get(3)->socket_read(destination, 1, 0, copy_target) == -11);
    assert(held->socket_read(destination, 1, 0, copy_target) == 1 && received[0] == sent[0]);
    assert(held->socket_write(source, 9, 0, copy_target) == 9 && !t.unpin(*held));
    assert(t.get(4)->socket_ready() == (input | read_hangup | output | hangup));
    assert(t.get(4)->socket_read(destination, 10, 0, copy_target) == 9);
    assert(!t.get(4)->socket_read(destination, 1, 0, copy_target));
    assert(t.get(4)->socket_write(source, 1, 0, copy_target) == -32);
    std::puts("MWH_SOCKET_HOST half_close_drain_eof_epipe_dup_and_pinned_reuse PASS");
}

static void admission() {
    scenario s;
    auto& t = s.table;
    for (u32 fd = 3; fd < 255; ++fd) assert(t.dup(1) == fd);
    assert(s.pair(3, 255) == -24 && !copies && !t.get(255));
    assert(!t.close(3) && !s.pair(3, 255) && !t.close_all());

    // Both slots are vacant but first zero, then only one, description is free.
    for (u32 fd = 0; fd < 256; ++fd) assert(t.eventfd(fd, 0) == fd);
    auto* first = t.pin(3);
    auto* second = t.pin(4);
    assert(first && second && !t.close(3) && !t.close(4));
    assert(s.pair(3, 4) == -23 && !copies && !t.unpin(*first));
    assert(s.pair(3, 4) == -23 && !copies && !t.get(3) && !t.get(4));
    assert(!t.unpin(*second));
    available = 4;
    for (u32 i = 0; i < 128; ++i)
        assert(s.pair(3, 4) == -14 && copies == 1 && !t.get(3) && !t.get(4));
    available = sizeof(bytes);
    assert(!s.pair(3, 4) && t.get(5)->counter == 5);
    std::puts("MWH_SOCKET_HOST slot_description_and_pair_copyout_recovery PASS");
}

static void pair_rotation() {
    scenario s;
    auto& t = s.table;
    for (u32 fd = 3; fd < 131; fd += 2) {
        assert(!s.pair(fd, fd + 1));
        sent[0] = static_cast<u8>(fd);
        assert(t.get(fd)->socket_write(source, 1, 0, copy_target) == 1);
    }
    assert(s.pair(131, 132) == -23 && !copies && !t.get(131) && !t.get(132));
    for (u32 i = 0; i < 128; ++i) {
        const u32 fd = 3 + 2 * ((17 * i) % 64);
        auto* held = t.pin(fd + 1);
        assert(held && !t.close(fd) && !t.close(fd + 1));
        assert(s.pair(fd, fd + 1) == -23 && !copies);
        assert(held->socket_read(destination, 1, peek, copy_target) == 1 && received[0] == fd);
        assert(!t.unpin(*held) && !s.pair(fd, fd + 1));
        assert(t.get(fd + 1)->socket_read(destination, 1, 0, copy_target) == -11);
        sent[0] = static_cast<u8>(fd);
        assert(t.get(fd)->socket_write(source, 1, 0, copy_target) == 1);
    }
    assert(!t.close_all());
    for (u32 fd = 0; fd < 128; fd += 2) assert(!s.pair(fd, fd + 1));
    std::puts("MWH_SOCKET_HOST 64_pair_rotation_last_pin_and_recovery PASS");
}

static void socket_names() {
    mwh::linux_display display;
    scenario s;
    auto& t = s.table;
    auto query = [&](u32 fd, bool peer, u32 size, i64 expected, u32 full) {
        std::memset(received, 0x5a, 110);
        std::memcpy(bytes + 8, &size, 4);
        assert(display.socket_name(t, fd, destination, base + 8, peer, copy_target) == expected);
        u32 actual;
        std::memcpy(&actual, bytes + 8, 4);
        assert(actual == full && received[size < full ? size : full] == 0x5a);
    };
    assert(display.socket_name(t, 3, 0, 0, true, copy_target) == -9);
    assert(display.socket_name(t, 1, 0, 0, false, copy_target) == -88);
    assert(display.socket(t, 1, stream, 0) == 3);
    assert(display.socket_name(t, 3, 0, 0, true, copy_target) == -107);
    assert(display.socket_name(t, 3, destination, 0, false, copy_target) == -14);
    query(3, false, 110, 0, 2);
    assert(received[0] == 1 && !received[1]);
    const u32 negative = 0xffffffff;
    std::memcpy(bytes + 8, &negative, 4);
    assert(display.socket_name(t, 3, destination, base + 8, false, copy_target) == -22);
    const char path[] = "/tmp/.X11-unix/X0";
    constexpr u32 full = 2 + sizeof(path);
    for (u32 prefix = 0; prefix <= 1; ++prefix) {
        std::memset(sent, 0, 110);
        sent[0] = 1;
        std::memcpy(sent + 2 + prefix, path, sizeof(path) - 1);
        assert(!display.connect(t, 3, source, prefix ? full : full - 1, copy_target));
        assert(t.dup(3) == 4 && !t.close(3));
        for (u32 amount = 0; amount <= full + 2; ++amount) {
            query(4, true, amount, 0, full);
            assert(!std::memcmp(received, sent, amount < full ? amount : full));
        }
        query(4, false, 110, 0, 2);
        assert(display.socket_name(t, 4, 0, base + 8, true, copy_target) == -14);
        available = destination - base + 1;
        assert(display.socket_name(t, 4, destination, base + 8, true, copy_target) == -14);
        available = sizeof(bytes);
        assert(!t.get(4)->shutdown(2));
        query(4, true, 110, 0, full);
        assert(!t.close(4) && !display.active());
        if (!prefix) assert(display.socket(t, 1, stream, 0) == 3);
    }
    assert(!s.pair(3, 4));
    query(3, true, 110, 0, 2);
    assert(!t.close(3));
    query(4, true, 110, 0, 2);
    std::puts("MWH_SOCKET_HOST unix_names_truncation_alias_fault_shutdown_and_reuse PASS");
}

int main() {
    for (u32 i = 0; i < 4096; ++i) sent[i] = static_cast<u8>(17 * i + i / 251);
    flags_and_errors();
    stream_and_faults();
    shutdown_and_lifetime();
    admission();
    pair_rotation();
    socket_names();
}
'''


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--sanitize', action='store_true')
    args = parser.parse_args()
    compiler = shlex.split(os.environ.get('CXX', 'c++'))
    if not compiler:
        parser.error('CXX must name a compiler')
    with tempfile.TemporaryDirectory(prefix='xos_mwh_socket_') as temporary:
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
