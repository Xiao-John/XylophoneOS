#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Exercise MWH anonymous pipe semantics with the production descriptor table."""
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
#include <memory>
#include "linux_descriptors.hpp"
using namespace xos;
using namespace xos::mwh;
static_assert(linux_pipe::capacity == 4096 && linux_descriptors::pipe_limit == 32);
static u64 fault;
static u64 addr(const void* p) { return reinterpret_cast<u64>(p); }
static i64 copy_target(u64 address, void* data, u64 length, bool write) {
    assert(address >= 4096 && length && length <= 4096);
    if (address == fault) --length;
    if (write) std::memcpy(reinterpret_cast<void*>(address), data, length);
    else std::memcpy(data, reinterpret_cast<const void*>(address), length);
    return static_cast<i64>(length);
}

struct scenario {
    std::unique_ptr<linux_descriptors> storage = std::make_unique<linux_descriptors>();
    linux_descriptors& table = *storage;
    i32 pair[2]{};
    scenario() { table.init([](u32) -> i64 { std::abort(); }); }
    ~scenario() { assert(!table.close_all()); }
    i64 open(u32 flags = 0) { return table.pipe(flags, addr(pair), copy_target); }
};

static void admission() {
    scenario s;
    auto& t = s.table;
    assert(s.open(0x4000) == -22 && t.pipe(0, 0, copy_target) == -14);
    assert(t.pipe(0, ~u64{3}, copy_target) == -14 && t.pipe(0, addr(s.pair), nullptr) == -14);
    fault = addr(s.pair);
    for (unsigned i = 0; i < 33; ++i) assert(s.open() == -14);
    assert(!t.get(3) && !t.get(4));
    fault = 0;
    assert(!s.open(0x80800) && s.pair[0] == 3 && s.pair[1] == 4);
    auto& r = *t.get(3);
    auto& w = *t.get(4);
    assert(t.generation(3) == 1 && t.generation(4) == 1 && r.identity != w.identity);
    assert(r.is_pipe() && !r.pipe_writer() && w.pipe_writer() && w.pipe_peer(r) && r.pipe_peer(w));
    assert(t.fcntl(3, 1, 0) == 1 && t.fcntl(4, 1, 0) == 1);
    assert(t.fcntl(3, 3, 0) == 0x800 && t.fcntl(4, 3, 0) == 0x801);
    assert(t.dup(4) == 5 && !t.fcntl(5, 1, 0) && !t.fcntl(5, 4, 0));
    assert(t.fcntl(4, 3, 0) == 1 && t.fcntl(3, 3, 0) == 0x800);
    assert(t.fcntl(3, 1032, 0) == 4096 && t.fcntl(4, 1031, 1) == 4096);
    assert(t.fcntl(5, 1031, 4096) == 4096 && t.fcntl(3, 1031, 4097) == -1);
    assert(t.fcntl(1, 1032, 0) == -9 && t.seek(3, 0, 0) == -29 && t.seek(5, 1, 2) == -29);
    assert(r.pipe_transfer(true, 0, 0, nullptr) == -9 && w.pipe_transfer(false, 0, 1, nullptr) == -9);
    assert(!r.pipe_ready() && w.pipe_ready() == 0x104 && !r.pipe_can_transfer(false, 1));
    assert(r.pipe_transfer(false, 0, 1, nullptr) == -11 && !r.pipe_transfer(false, 0, 0, nullptr));
    assert(!s.open() && !r.pipe_peer(*t.get(7)) && !w.pipe_peer(*t.get(5)));
    std::puts("MWH_PIPE_HOST copyout_rollback_identity_flags_size_and_direction PASS");
}

static void atomic_and_short() {
    scenario s;
    assert(!s.open());
    auto& r = *s.table.get(3);
    auto& w = *s.table.get(4);
    u8 source[4097], output[4096]{};
    for (unsigned i = 0; i < sizeof(source); ++i) source[i] = static_cast<u8>(i * 13);
    assert(w.pipe_transfer(true, 0, 1, copy_target) == -14);
    assert(w.pipe_transfer(true, addr(source), 4090, copy_target) == 4090);
    assert(r.pipe_transfer(false, addr(output), 4088, copy_target) == 4088);
    assert(!std::memcmp(output, source, 4088) && r.pipe_bytes() == 2 && w.pipe_bytes() == 2);
    assert(!w.pipe_can_transfer(true, 4095) && !w.pipe_can_transfer(true, 4096));
    assert(w.pipe_transfer(true, 0, 4096, nullptr) == -11 && w.pipe_can_transfer(true, 4097));
    // The second segment of each transfer faults after touching its prefix.
    fault = addr(source) + 6;
    assert(w.pipe_transfer(true, addr(source), 4094, copy_target) == -14 && r.pipe_bytes() == 2);
    fault = 0;
    assert(w.pipe_transfer(true, addr(source), 4097, copy_target) == 4094);
    assert(!w.pipe_ready() && !w.pipe_can_transfer(true, 1) && !w.pipe_can_transfer(true, 4097));
    assert(w.pipe_can_transfer(true, 0) && !w.pipe_transfer(true, 0, 0, nullptr));
    fault = addr(output) + 8;
    assert(r.pipe_transfer(false, addr(output), 4096, copy_target) == -14 && w.pipe_bytes() == 4096);
    fault = 0;
    assert(r.pipe_transfer(false, addr(output), 5000, copy_target) == 4096);
    assert(!std::memcmp(output, source + 4088, 2) && !std::memcmp(output + 2, source, 4094));
    assert(!r.pipe_ready() && w.pipe_can_transfer(true, 4096));
    assert(w.pipe_transfer(true, addr(source), 4096, copy_target) == 4096);
    assert(r.pipe_transfer(false, addr(output), 4096, copy_target) == 4096);
    assert(!std::memcmp(output, source, 4096) && !r.pipe_bytes());
    std::puts("MWH_PIPE_HOST atomic_pipe_buf_short_write_and_wrap_copy_rollback PASS");
}

static void endpoints() {
    scenario s;
    auto& t = s.table;
    assert(!s.open() && t.dup(4) == 5);
    auto& r = *t.get(3);
    auto* writer = t.pin(4);
    assert(writer && !t.close(4) && !t.close(5) && t.eventfd(1, 0) == 4);
    assert(!r.pipe_ready() && !r.pipe_peer(*t.get(4)));
    assert(writer->pipe_transfer(true, addr("abc"), 3, copy_target) == 3 && r.pipe_ready() == 0x41);
    assert(!t.unpin(*writer) && r.pipe_ready() == 0x51 && r.pipe_can_transfer(false, 3));
    char result[8]{};
    assert(r.pipe_transfer(false, addr(result), 8, copy_target) == 3 && !std::strcmp(result, "abc"));
    assert(r.pipe_ready() == 0x10 && r.pipe_can_transfer(false, 1));
    assert(!r.pipe_transfer(false, 0, 1, nullptr) && !t.close(3) && !t.close(4));
    assert(!s.open());
    auto& w = *t.get(4);
    assert(!t.close(3) && w.pipe_ready() == 0x10c && w.pipe_can_transfer(true, 1));
    assert(w.pipe_transfer(true, 0, 1, nullptr) == -32 && !w.pipe_transfer(true, 0, 0, nullptr));
    std::puts("MWH_PIPE_HOST pin_reuse_drain_eof_and_broken_pipe PASS");
}

static void vector_offsets() {
    scenario s;
    assert(!s.open());
    auto& r = *s.table.get(3);
    auto& w = *s.table.get(4);
    u8 scratch[4088]{};
    assert(w.pipe_transfer(true, addr(scratch), sizeof(scratch), copy_target) == 4088);
    assert(r.pipe_transfer(false, addr(scratch), sizeof(scratch), copy_target) == 4088);
    char data[] = "abcdefghijklm", result[13]{};
    for (unsigned phase = 0; phase < 2; ++phase) {
        const bool write = !phase;
        auto& endpoint = write ? w : r;
        for (unsigned attempt = 0; attempt < 2; ++attempt) {
            unsigned calls = 0;
            const auto transfer = [&](u64 offset, void* part, u64 size, bool to_user) -> i64 {
                assert(to_user != write && offset == (calls ? 8u : 0u) && size == (calls ? 5u : 8u));
                ++calls;
                if (offset && !attempt) return -14;
                return copy_target(addr(write ? data : result) + offset, part, size, to_user);
            };
            assert(endpoint.pipe_transfer_parts(write, 13, transfer) == (attempt ? 13 : -14));
            assert(calls == 2 && r.pipe_bytes() == (write == bool(attempt) ? 13u : 0u));
        }
    }
    assert(!std::memcmp(data, result, sizeof(result)));
    std::puts("MWH_PIPE_HOST vector_offsets_and_second_copy_error_preserve_queue PASS");
}

static void queued_rights() {
    scenario s;
    auto& t = s.table;
    i32 pair[2]{};
    assert(!s.open() && !t.socketpair(1, 1, 0, addr(pair), copy_target));
    auto& channel = *t.get(pair[0]);
    auto& peer = *t.get(pair[1]);
    linux_rights held{};
    assert(!t.hold_rights(s.pair, 2, held));
    assert(channel.socket_write(addr("!"), 1, 0, copy_target, held) == 1 && !held.count);
    assert(!t.close(3) && !t.close(4) && t.eventfd(0, 0) == 3);
    const linux_rights* queued = nullptr;
    assert(peer.socket_peek(1, queued) == 1 && queued && queued->count == 2);
    i32 fds[2]{};
    assert(!t.plan_rights(*queued, 2, fds) && fds[0] == 4 && fds[1] == 7);
    assert(!t.install_rights(*queued, 2, fds, true) && !peer.socket_consume(1));
    auto& w = *t.get(7);
    assert(w.pipe_peer(*t.get(4)) && t.fcntl(7, 1, 0) == 1);
    assert(!t.hold_rights(fds, 1, held));
    assert(channel.socket_write(addr("!"), 1, 0, copy_target, held) == 1 && !t.close(4));
    u8 bytes[4096]{};
    assert(w.pipe_transfer(true, addr(bytes), sizeof(bytes), copy_target) == 4096);
    assert(!w.pipe_can_transfer(true, 1) && !t.close(pair[1]));
    assert(w.pipe_ready() == 8 && w.pipe_can_transfer(true, 1) && w.pipe_transfer(true, 0, 1, nullptr) == -32);
    std::puts("MWH_PIPE_HOST rights_transfer_and_last_queued_reader_close PASS");
}

static void limits() {
    scenario s;
    auto& t = s.table;
    for (u32 i = 3; i < 255; ++i) assert(t.eventfd(0, 0) == i);
    assert(s.open() == -24 && !t.get(255) && t.eventfd(0, 0) == 255);
    auto* a = t.pin(3);
    auto* b = t.pin(4);
    assert(a && b && !t.close(3) && !t.close(4) && s.open() == -23);
    assert(!t.unpin(*a) && s.open() == -23 && !t.unpin(*b));
    for (u32 i = 5; i < 256; ++i) assert(!t.close(i));
    for (u32 turn = 0; turn < 4; ++turn) {
        for (i32 i = 0; i < 32; ++i) {
            assert(!s.open() && s.pair[0] == 3 + i * 2 && s.pair[1] == 4 + i * 2);
            assert(!t.get(s.pair[0])->pipe_bytes());
        }
        assert(t.get(4)->pipe_transfer(true, addr("x"), 1, copy_target) == 1);
        assert(s.open() == -23 && !t.close(3) && s.open() == -23);
        auto* pinned = t.pin(4);
        assert(pinned && !t.close(4) && s.open() == -23 && !t.unpin(*pinned));
        assert(!s.open() && !t.get(3)->pipe_bytes());
        for (u32 fd = 3; fd < 67; ++fd) assert(!t.close(fd));
    }
    std::puts("MWH_PIPE_HOST fd_description_and_32_pair_capacity_recovery PASS");
}

int main() {
    admission();
    atomic_and_short();
    vector_offsets();
    endpoints();
    queued_rights();
    limits();
}
'''


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--sanitize', action='store_true')
    args = parser.parse_args()
    compiler = shlex.split(os.environ.get('CXX', 'c++'))
    if not compiler:
        parser.error('CXX must name a compiler')
    with tempfile.TemporaryDirectory(prefix='xos_mwh_pipe_') as temporary:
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
