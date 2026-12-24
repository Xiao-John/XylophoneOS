#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Exercise the production MWH descriptor table with a recording Files close callback."""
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
#include <limits>
#include "linux_descriptors.hpp"
using namespace xos;
using mwh::linux_descriptors;

// Linux x86-64 constants, independent of the host libc.
constexpr u32 dup_fd = 0, get_fd = 1, set_fd = 2, get_fl = 3, set_fl = 4, dup_cloexec = 1030;
constexpr u32 nonblock = 0x800, largefile = 0x8000, cloexec = 0x80000;
static_assert(linux_descriptors::limit == 256);
static bool released[512];
static i64 close_file(u32 handle) {
    assert(handle >= 10 && handle < 512 && !released[handle]);
    released[handle] = true;
    if (handle == 20 || handle == 22) return -5;
    return handle == 21 || handle == 23 ? -28 : 0;
}

static void aliases_and_offsets() {
    linux_descriptors table{};
    table.init(close_file);
    for (u32 fd = 0; fd < 3; ++fd) {
        const auto* stream = table.get(fd);
        assert(stream && stream->console && stream->handle == fd && table.generation(fd));
        assert(table.fcntl(fd, get_fl, 0) == (fd ? 1 : 0) && table.seek(fd, 0, 1) == -29);
    }
    assert(table.dup2(2, 1) == 1 && table.close(2) == 0);
    assert(table.get(1)->console && table.get(1)->handle == 2);
    assert(table.open(10, 17, cloexec) == 2 && table.dup(2) == 3);
    const auto* file = table.get(2);
    assert(!file->console && file == table.get(3) && file->references == 2);
    assert(table.open(11, 17, 0) == 4 && table.get(4)->identity != file->identity);
    assert(table.fcntl(2, get_fd, 0) == 1 && table.fcntl(3, get_fd, 0) == 0);
    assert(table.fcntl(3, set_fd, 3) == 0 && table.fcntl(2, set_fd, 0) == 0);
    assert(table.fcntl(3, get_fd, 0) == 1 && table.fcntl(2, get_fd, 0) == 0);
    assert(table.fcntl(3, set_fl, nonblock | 1) == 0 && table.fcntl(2, set_fl, cloexec) == -22);
    assert(table.fcntl(2, get_fl, 0) == (largefile | nonblock) && table.fcntl(4, get_fl, 0) == largefile);
    assert(table.seek(2, -2, 2) == 15 && table.seek(3, 2, 1) == 17 && table.get(4)->offset == 0);
    constexpr i64 last = 0xffffffffLL;
    assert(table.seek(3, last, 0) == last && table.seek(2, 1, 1) == -22);
    assert(table.seek(2, std::numeric_limits<i64>::max(), 1) == -22);
    assert(table.seek(3, std::numeric_limits<i64>::min(), 2) == -22);
    assert(table.seek(3, -1, 0) == -22 && table.seek(2, 0, 3) == -22 && file->offset == last);
    assert(table.seek(2, -last, 1) == 0 && table.get(3)->offset == 0);
    assert(table.fcntl(2, dup_cloexec, 40) == 40 && table.fcntl(40, get_fd, 0) == 1);
    assert(table.fcntl(40, dup_fd, 40) == 41 && table.fcntl(41, get_fd, 0) == 0);
    assert(table.close(2) == 0 && file->references == 3 && !released[10]);
    assert(table.close_all() == 0 && released[10] && released[11]);
    std::puts("MWH_FD_HOST aliases_flags_console_and_offsets PASS");
}

static void replacement_and_errors() {
    linux_descriptors table{};
    table.init(close_file);
    assert(table.open(19, 8, 1) == -30 && table.open(20, 8, 0) == 3 && table.open(21, 8, cloexec) == 4);
    const auto generation = table.generation(4);
    assert(generation && table.dup2(4, 4) == 4 && table.dup3(4, 4, 0) == -22);
    assert(table.dup2(5, 4) == -9 && table.dup3(3, 4, nonblock) == -22 && table.dup2(3, 256) == -9);
    assert(table.get(4)->handle == 21 && table.generation(4) == generation && table.fcntl(4, get_fd, 0) == 1);
    assert(table.fcntl(3, dup_fd, 256) == -22 && table.fcntl(3, dup_cloexec, ~u64{0}) == -22);
    assert(table.fcntl(3, 777, 0) == -22 && table.fcntl(256, get_fl, 0) == -9);
    // Replacing the target suppresses its close error. An explicit final close reports it.
    assert(!released[21] && table.dup2(3, 4) == 4 && released[21]);
    assert(table.generation(4) != generation && table.fcntl(4, get_fd, 0) == 0);
    assert(table.dup3(3, 4, cloexec) == 4 && table.fcntl(4, get_fd, 0) == 1);
    assert(table.get(3) == table.get(4) && table.get(3)->references == 2);
    assert(table.close(3) == 0 && !released[20] && table.close(4) == -5 && released[20]);
    assert(!table.get(4) && !table.generation(4) && table.close(4) == -9 && table.dup2(4, 4) == -9);
    assert(table.dup(4) == -9 && table.seek(4, 0, 0) == -9 && !table.get(256) && !table.generation(256));
    assert(table.open(22, 1, 0) == 3 && table.open(23, 1, 0) == 4 && table.open(24, 1, 0) == 5);
    assert(table.close_all() == -5 && released[22] && released[23] && released[24] && !released[19]);
    assert(table.close_all() == 0);
    std::puts("MWH_FD_HOST atomic_replacement_and_final_close_errors PASS");
}

static void capacity_and_reuse() {
    linux_descriptors table{};
    table.init(close_file);
    assert(table.close_all() == 0);
    for (u32 fd = 0; fd < 256; ++fd) assert(table.open(100 + fd, 0, 0) == fd);
    const auto generation = table.generation(255);
    const auto identity = table.get(255)->identity;
    assert(table.open(400, 1, 0) == -24 && table.dup(0) == -24 && table.fcntl(0, dup_fd, 255) == -24);
    assert(table.get(0)->references == 1 && table.generation(255) == generation && !released[400]);
    assert(table.dup2(0, 1) == 1 && released[101] && table.get(0)->references == 2);
    assert(table.close(255) == 0 && released[355] && !table.generation(255));
    assert(table.open(401, 1, nonblock) == 255 && table.get(255)->identity != identity);
    assert(table.generation(255) && table.generation(255) != generation && (table.get(255)->flags & nonblock));
    assert(table.close_all() == 0 && released[401] && !released[400]);
    for (u32 fd = 0; fd < 256; ++fd) assert(released[100 + fd] && !table.get(fd) && !table.generation(fd));
    std::puts("MWH_FD_HOST emfile_ownership_and_generation_reuse PASS");
}

int main() {
    aliases_and_offsets();
    replacement_and_errors();
    capacity_and_reuse();
}
'''


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--sanitize', action='store_true')
    args = parser.parse_args()
    compiler = shlex.split(os.environ.get('CXX', 'c++'))
    if not compiler:
        parser.error('CXX must name a compiler')
    with tempfile.TemporaryDirectory(prefix='xos_mwh_fd_') as temporary:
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
