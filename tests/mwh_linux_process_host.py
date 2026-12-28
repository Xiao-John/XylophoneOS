#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Validate MWH Linux fork/execve decoding, wait status and shared descriptions."""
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
#include "linux_spawn.hpp"
#include "linux_exec.hpp"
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
static void spawn_scope() {
    u64 args[6]{0x4111, 0x50000000};
    assert(spawn_clone(56, args) && !spawn_clone(57, args) && !spawn_clone(435, args));
    for (unsigned bit = 0; bit < 64; ++bit) {
        args[0] = 0x4111 ^ (u64{1} << bit);
        assert(!spawn_clone(56, args));
    }
    assert(spawn_stack_valid(0x40000010) && spawn_stack_valid(0x80000000));
    assert(!spawn_stack_valid(0x40000000) && !spawn_stack_valid(0x80000010));
    for (u32 i = 1; i < 16; ++i) assert(!spawn_stack_valid(0x50000000 + i));
    for (u64 i = 0; i <= 512; ++i) {
        const bool allowed = i == 3 || i == 13 || i == 14 || i == 33 || i == 39 || i == 59 ||
            i == 60 || i == 72 || i == 110 || i == 186 || i == 231 || i == 257 || i == 302;
        assert(spawn_helper_call(i) == allowed);
    }
    assert(!spawn_helper_call(~u64{0}));
    linux_spawn_wait pending{};
    assert(!pending.holds(0) && !pending.can_resume(0));
    pending = {43, 5, false};
    assert(pending.holds(5) && !pending.holds(4) && !pending.can_resume(43));
    pending.released = true;
    assert(!pending.holds(5) && !pending.can_resume(44) && pending.can_resume(43));
    std::puts("MWH_PROCESS_HOST spawn_flags_stack_helper_scope_and_parent_release PASS");
}
static void exec_arguments() {
    constexpr u64 base = 0x40000000, page = 4096;
    static char memory[8 * page];
    u64 copied = 0;
    auto bounded = [&](u64 address, void* data, u64 length, bool write) -> i64 {
        assert(!write && length && length <= 64);
        if (address < base || address - base >= sizeof(memory) ||
            length > sizeof(memory) - (address - base)) return -3;
        copied += length;
        std::memcpy(data, memory + (address - base), length);
        return static_cast<i64>(length);
    };
    auto slot = [](u64 offset, u64 value) { std::memcpy(memory + offset, &value, sizeof(value)); };
    image_arguments packet;
    image_parameters values{};
    const auto last = sizeof(memory) - 2;
    std::memcpy(memory + last, "/", 2);
    u64 args[]{base + last, 0, 0};
    assert(!packet.capture(args, bounded) && packet.unpack(values));
    assert(!std::strcmp(values.path, "/") && values.argc == 1 && !values.envc && !*values.argv[0]);
    args[1] = base;
    args[2] = base + 2048;
    std::memcpy(memory + page - 2, "t x;", 5);
    for (u32 i = 0; i < exec_vector_limit; ++i) {
        slot(8*i, base + page - 2);
        slot(2048 + 8*i, base + page - 2);
    }
    assert(!packet.capture(args, bounded) && packet.unpack(values) && values.argc == 24 && values.envc == 24);
    assert(!std::strcmp(values.argv[23], "t x;") && !std::strcmp(values.envp[23], "t x;"));
    ++packet.header.reserved;
    assert(!packet.unpack(values));
    --packet.header.reserved;
    ++packet.header.bytes;
    assert(!packet.unpack(values));
    --packet.header.bytes;
    packet.data[packet.header.bytes - 1] = 'x';
    assert(!packet.unpack(values));
    packet.header.bytes = ~u32{0};
    assert(!packet.unpack(values));
    slot(2048 + 8*24, base + last);
    assert(packet.capture(args, bounded) == -7);
    args[2] = 0;
    slot(8*24, base + last);
    assert(packet.capture(args, bounded) == -7);
    args[1] = ~u64{3};
    assert(packet.capture(args, bounded) == -14);
    args[1] = base;
    slot(0, base - 1);
    assert(packet.capture(args, bounded) == -14);
    slot(0, base + 2*page);
    std::memset(memory + 2*page, 'a', page);
    assert(packet.capture(args, bounded) == -7);
    memory[3*page-1] = 0;
    for (u32 i = 1; i < 3; ++i) slot(8*i, base + 2*page);
    slot(24, base + 2*page + 2);
    slot(32, 0);
    copied = 0;
    assert(!packet.capture(args, bounded) && packet.header.bytes == sizeof(packet.data) &&
           packet.unpack(values) && values.argc == 4 && std::strlen(values.argv[3]) == 4093 && copied < 65536);
    slot(24, base + 2*page + 1);
    assert(packet.capture(args, bounded) == -7);
    args[0] = base + 2*page;
    assert(packet.capture(args, bounded) == -36);
    args[0] = base + last;
    memory[last] = 'x';
    assert(packet.capture(args, bounded) == -95);
    memory[last] = 0;
    assert(packet.capture(args, bounded) == -2);
    args[0] = 0;
    assert(packet.capture(args, bounded) == -14);
    std::puts("MWH_PROCESS_HOST exec_pointer_capture_counted_payload_and_bounds PASS");
}
static void exec_descriptions() {
    static linux_descriptors table;
    table.init(close_file);
    assert(table.eventfd(17, 0x80000) == 3 && table.dup(3) == 4 && !table.inherit(1));
    auto* counter = table.get(3);
    assert(table.select_process(1) && !table.close_on_exec() && !table.close_on_exec());
    assert(!table.get(3) && table.get(4) == counter && counter->references == 3);
    assert(table.select_process(0) && table.get(3) == counter && table.fcntl(3, 1, 0) == 1);
    assert(!table.close_all() && counter->references == 1 && table.select_process(1));
    u64 value = 0;
    assert(table.get(4)->counter_read(value) == 8 && value == 17 && !table.close_all());
    std::puts("MWH_PROCESS_HOST exec_cloexec_alias_and_parent_reference PASS");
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
int main() { decode(); spawn_scope(); exec_arguments(); exec_descriptions(); statuses(); references(); socket_lifetime(); display_scope(); }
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
