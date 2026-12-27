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
    assert(table.inherit(1) == -95 && file->references == 2);
    assert(!table.close(pair[0]) && !table.close(pair[1]));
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
int main() { decode(); statuses(); references(); }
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
