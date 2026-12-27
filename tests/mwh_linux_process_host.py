#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Validate MWH Linux fork decoding, wait status and shared descriptions."""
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
#include "linux_processes.hpp"
#include "linux_descriptors.hpp"
#include "linux_display.hpp"
namespace xos::mwh::x11_bridge {
static int closed;
i64 open() { return 0; }
void close() { ++closed; }
}
using namespace xos;
using namespace xos::mwh;

static u32 closed;
static i64 close_file(u32 handle) {
    assert(handle == 123 && !closed);
    ++closed;
    return 0;
}
static i64 copy_target(u64 address, void* data, u64 length, bool write) {
    if (write) std::memcpy(reinterpret_cast<void*>(address), data, length);
    else std::memcpy(data, reinterpret_cast<const void*>(address), length);
    return static_cast<i64>(length);
}
static void decode() {
    linux_fork_options fork{};
    u64 args[6]{0x1200011, 0, 0, 0x1234};
    assert(!decode_linux_fork(56, args, fork) && fork.set_tid && fork.clear_tid && fork.child_tid == 0x1234);
    args[0] |= 0x100;
    assert(decode_linux_fork(56, args, fork) == -22);
    args[0] = 17;
    args[1] = 0x8000;
    assert(decode_linux_fork(56, args, fork) == -22);
    assert(!decode_linux_fork(57, args, fork) && !fork.set_tid && !fork.clear_tid && !fork.child_tid);
    linux_wait_options wait{};
    args[0] = 0xffffffffu;
    args[2] = 1;
    args[3] = 0;
    assert(!decode_linux_wait(args, wait) && wait.matches(2) && wait.matches(3) && !wait.matches(0));
    assert(wait.address == 0x8000 && wait.nohang);
    args[0] = 0x100000002ull;
    args[2] = 0x100000000ull;
    assert(!decode_linux_wait(args, wait) && wait.matches(2) && !wait.matches(3) && !wait.nohang);
    args[2] = 2;
    assert(decode_linux_wait(args, wait) == -22);
    args[2] = 0; args[3] = 1;
    assert(decode_linux_wait(args, wait) == -95);
    args[3] = 0; args[0] = 0;
    assert(decode_linux_wait(args, wait) == -95);
    args[0] = ~u64{1};
    assert(decode_linux_wait(args, wait) == -95);
    std::puts("MWH_PROCESS_HOST clone_and_wait_arguments PASS");
}
static void statuses() {
    process_status status{};
    status.outcome = process_outcome::exited;
    status.code = 139;
    assert(linux_wait_status(status, 0) == 139 * 256);
    assert(linux_wait_status(status, 11) == 11);
    status.code = -1;
    assert(linux_wait_status(status, 0) == 255 * 256);
    status.outcome = process_outcome::faulted;
    status.vector = 14;
    assert(linux_wait_status(status, 0) == 11);
    status.vector = 6;
    assert(linux_wait_status(status, 0) == 4);
    status.vector = 0;
    assert(linux_wait_status(status, 0) == 8);
    status.outcome = process_outcome::killed;
    assert(linux_wait_status(status, 0) == 9);
    std::puts("MWH_PROCESS_HOST exit_signal_and_fault_status PASS");
}
static void references() {
    static linux_descriptors table;
    table.init(close_file);
    assert(table.open(123, 16, 0x80000) == 3 && table.dup(3) == 4);
    auto* file = table.get(3);
    assert(table.inherit(0) == -22 && table.inherit(linux_process_limit) == -22);
    assert(!table.select_process(linux_process_limit) && table.get(3) == file);
    assert(table.epoll(0) == 5 && table.inherit(1) == -95 && file->references == 2);
    assert(!table.close(5));
    i32 pair[2]{};
    assert(!table.socketpair(1, 1, 0, reinterpret_cast<u64>(pair), copy_target));
    assert(table.epoll(0) == 7 && table.inherit(1) == -95 && file->references == 2);
    assert(table.get(pair[0])->references == 1 && table.get(pair[1])->references == 1);
    assert(!table.close(7) && !table.close(pair[0]) && !table.close(pair[1]));
    assert(!table.pipe(0, reinterpret_cast<u64>(pair), copy_target));
    assert(table.eventfd(9, 0) == 7);
    for (u32 i = 1; i < linux_process_limit; ++i) assert(!table.inherit(i) && table.inherit(i) == -16);
    assert(file->references == 2 * linux_process_limit);
    assert(table.select_process(1) && table.get(3) == file);
    assert(!table.fcntl(3, 2, 0) && !table.fcntl(3, 4, 0x800));
    assert(table.seek(4, 6, 0) == 6 && !table.close(4));
    u64 count = 0;
    assert(table.get(7)->counter_read(count) == 8 && count == 9);
    assert(table.select_process(0) && table.get(4) == file && table.fcntl(3, 1, 0) == 1);
    assert((table.fcntl(3, 3, 0) & 0x800) && table.seek(3, 0, 1) == 6 && !table.get(7)->readable());
    assert(!table.close(pair[1]) && !table.get(pair[0])->pipe_can_transfer(false, 1));
    for (u32 i = 1; i < linux_process_limit; ++i) {
        assert(table.select_process(i) && !table.close_all() && !closed);
        assert(table.select_process(0));
        assert(table.get(pair[0])->pipe_can_transfer(false, 1) == (i + 1 == linux_process_limit));
    }
    assert(!table.inherit(1) && !table.close_all() && !closed);
    assert(table.select_process(1) && !table.close_all() && closed == 1);
    std::puts("MWH_PROCESS_HOST per_process_fds_shared_offset_flags_counter_and_last_close PASS");
}
static void socket_lifetime() {
    static linux_descriptors table;
    table.init(close_file);
    i32 pair[2]{};
    char byte = 'x';
    const u64 data = reinterpret_cast<u64>(&byte);
    // More iterations than the socket pool, alternating the record format.
    for (u32 i = 0; i < linux_descriptors::socket_limit + 2; ++i) {
        const u32 type = (i & 1) ? 5 : 1;
        linux_credentials creator{static_cast<i32>(i + 1), 1000, 1000};
        assert(!table.socketpair(1, type | 0x80000, 0, reinterpret_cast<u64>(pair), copy_target, creator));
        auto* a = table.get(pair[0]);
        auto* b = table.get(pair[1]);
        assert(a->socket_credentials().pid == creator.pid && b->is_seqpacket() == (type == 5));
        assert(!(a->socket_ready() & 1) && table.dup(pair[1]) == 5);
        const i32 fd = static_cast<i32>(table.eventfd(29, 0));
        linux_rights held;
        assert(fd == 6 && !table.hold_rights(&fd, 1, held));
        auto* attachment = table.get(fd);
        assert(a->socket_write(data, 1, 0, copy_target, held) == 1 && !table.close(fd));
        assert(!table.inherit(1) && attachment->references == 1 && a->references == 2 && b->references == 4);
        assert(!table.close(pair[1]) && !table.close(5) && table.select_process(1));
        assert(table.get(pair[0]) == a && table.get(pair[1]) == b && !table.close(pair[0]));
        assert(table.pin(5) == b && !table.close_all() && b->references == 1);
        assert(a->socket_read(data, 1, 0, copy_target) == -11);
        assert(!(a->socket_ready() & 1) && attachment->references == 1);
        assert(b->socket_write(data, 1, 0, copy_target) == 1 && !table.unpin(*b));
        assert(!attachment->references && table.select_process(0) && (a->socket_ready() & 0x10));
        // A surviving endpoint is inheritable even after the peer is gone.
        assert(!table.inherit(1) && table.select_process(1));
        assert(a->socket_read(data, 1, 0, copy_target) == 1 && byte == 'x');
        assert(a->socket_read(data, 1, 0, copy_target) == 0 && !table.close_all());
        assert(table.select_process(0) && !table.close(pair[0]));
    }
    std::puts("MWH_PROCESS_HOST inherited_stream_and_packet_pins_queued_rights_eof_and_reuse PASS");
}

static void display_scope() {
    static linux_descriptors table;
    table.init(close_file);
    linux_display display;
    i32 pair[2]{};
    assert(!table.socketpair(1, 1, 0, reinterpret_cast<u64>(pair), copy_target));
    const i64 fd = display.socket(table, 1, 1, 0);
    assert(fd == 5 && table.dup(5) == 6 && table.inherit(1) == -95);
    assert(!table.get(5)->socket_credentials().pid && table.get(pair[0])->references == 1);
    const i32 counter = static_cast<i32>(table.eventfd(1, 0));
    linux_rights held;
    assert(counter == 7 && !table.hold_rights(&counter, 1, held));
    assert(table.get(5)->check_rights(held) == -107);
    struct { u16 family; char path[18]; } address{1, "/tmp/.X11-unix/X0"};
    assert(!display.connect(table, 5, reinterpret_cast<u64>(&address), sizeof(address), copy_target));
    assert(table.get(5)->check_rights(held) == -95 && !table.drop_rights(held));
    assert(!table.close(5) && table.inherit(1) == -95 && display.active() && !x11_bridge::closed);
    assert(table.select_process(1) && !table.get(0) && !table.get(pair[0]) && !table.get(6));
    assert(table.select_process(0) && !table.close(6) && !display.active() && x11_bridge::closed == 1);
    assert(!table.inherit(1) && !table.close_all() && table.select_process(1) && !table.close_all());
    std::puts("MWH_PROCESS_HOST display_unconnected_connected_alias_and_fork_rollback PASS");
}
int main() { decode(); statuses(); references(); socket_lifetime(); display_scope(); }
'''


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--sanitize', action='store_true')
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix='xos_mwh_process_') as temporary:
        path = Path(temporary) / 'probe'
        command = shlex.split(os.environ.get('CXX', 'c++')) + [
            '-std=c++20', '-O1', '-g', '-Wall', '-Wextra', '-Werror', '-UNDEBUG',
            '-I', str(root / 'src/shared/include'), '-I', str(root / 'src/user/mwh')]
        if args.sanitize:
            command += ['-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-fno-omit-frame-pointer']
        subprocess.run(command + ['-x', 'c++', '-', '-o', str(path)], input=fixture, text=True,
                       check=True, timeout=60)
        subprocess.run([str(path)], check=True, timeout=60)


if __name__ == '__main__':
    main()
