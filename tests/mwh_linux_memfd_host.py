#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Exercise MWH memfd page ownership and seals with the production descriptor table."""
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
#include <initializer_list>
#include "linux_descriptors.hpp"
using namespace xos;
using namespace xos::mwh;
using file = linux_memfd;
constexpr u32 page = file::page, add_seals = 1033, get_seals = 1034;
static_assert(page == 4096 && linux_descriptors::memory_limit == 32);

// Only object 1 commits pages. Other objects exercise the slot and VA
// allocator without reserving a writable host copy of the whole window.
alignas(page) static u8 bytes[5 * page];
static u64 addr(const void* p) { return reinterpret_cast<u64>(p); }
static u32 live, fail_at = 5, released;
static bool fail_release;
static i64 change_page(u64 address, bool create) {
    assert(address >= addr(bytes) && address < addr(bytes) + sizeof(bytes) && !(address % page));
    if (create) {
        assert(address == addr(bytes) + live * page);
        if (live == fail_at) return -12;
        std::memset(bytes + live * page, 0, page);
        ++live;
    } else {
        assert(live && address == addr(bytes) + (live - 1) * page);
        if (fail_release) return -12;
        --live;
        ++released;
        std::memset(bytes + live * page, 0xa5, page);
    }
    return 0;
}
static i64 copy_target(u64 address, void* data, u64 length, bool write) {
    if (write) std::memcpy(reinterpret_cast<void*>(address), data, length);
    else std::memcpy(data, reinterpret_cast<const void*>(address), length);
    return static_cast<i64>(length);
}
struct scenario {
    linux_descriptors table{};
    scenario() { table.init([](u32) -> i64 { std::abort(); }); }
    i64 create(u32 flags = 2) { return table.memfd(flags, addr(bytes), change_page); }
    ~scenario() {
        assert(!table.close_all() && !live);
        for (u8 slot = 1; slot <= 32; ++slot) assert(!table.memory_file(slot));
    }
};

static void creation() {
    scenario s;
    auto& t = s.table;
    assert(s.create(4) == -22 && t.memfd(0, addr(bytes), nullptr) == -38);
    for (u64 base : {u64{0}, addr(bytes) + 1, ~u64{0} - page + 1})
        assert(t.memfd(0, base, change_page) == -22);
    assert(!t.memory_file(0) && !t.memory_file(33) && s.create(1) == 3);
    auto* f = t.get(3)->memory;
    assert(f && t.memory_file(1) == f && !f->size() && f->may_write() && !live);
    assert(t.fcntl(3, 1, 0) == 1 && t.fcntl(3, 3, 0) == 0x8002);
    assert(t.fcntl(3, get_seals, 0) == file::seal && t.fcntl(3, add_seals, file::write) == -1);
    assert(t.fcntl(1, get_seals, 0) == -22 && t.fcntl(1, add_seals, 0) == -22);
    for (u32 i = 4; i < t.limit; ++i) assert(t.dup(3) == i);
    assert(s.create() == -24 && !t.memory_file(2));
    std::puts("MWH_MEMFD_HOST creation_flags_default_seal_and_fd_limit PASS");
}

static void growth() {
    scenario s;
    assert(s.create() == 3);
    auto* f = s.table.get(3)->memory;
    u8 out[6]{};
    assert(f->resize(~u64{0}) == -22 && f->resize(file::capacity + 1) == -27);
    assert(f->write_at(file::capacity, "x", 1) == -27 && f->write_at(1, "x", ~u64{0}) == -27);
    assert(f->read_at(~u64{0}, out, 1) == -22 && f->write_at(~u64{0}, "x", 1) == -22);
    assert(f->write_at(page, "x", 0) == 0 && !live);
    assert(f->write_at(page - 2, "abcd", 4) == 4 && live == 2);
    assert(s.table.seek(3, 0, 2) == page + 2 && f->read_at(page + 2, out, 1) == 0);
    for (fail_at = 2; fail_at < 5; ++fail_at) {
        const auto before = released;
        assert(f->write_at(4 * page, "x", 1) == -12);
        assert(f->size() == page + 2 && live == 2 && released - before == fail_at - 2);
        assert(f->read_at(page - 3, out, sizeof(out)) == 5 && !std::memcmp(out, "\0abcd", 5));
    }
    // A failure while undoing a partial allocation is an internal failure.
    fail_at = 4;
    fail_release = true;
    assert(f->resize(5 * page) == -4096 && f->size() == page + 2 && live == 4);
    fail_at = 5;
    fail_release = false;
    assert(!s.table.close(3) && !live);
    std::puts("MWH_MEMFD_HOST sparse_write_growth_rollback_and_cleanup_failure PASS");
}

static void truncation() {
    scenario s;
    assert(s.create() == 3);
    auto* f = s.table.get(3)->memory;
    assert(f->write_at(page - 2, "abcd", 4) == 4);
    f->retain_view(false);
    assert(f->resize(page - 1, page) == -16 && f->size() == page + 2 && live == 2);
    assert(!f->release_view(false) && f->active());
    assert(!f->resize(page - 1) && live == 1);
    assert(!f->resize(page + 2) && live == 2);
    u8 out[4]{};
    assert(f->read_at(page - 2, out, 4) == 4 && !std::memcmp(out, "a\0\0\0", 4));
    assert(!f->resize(0) && !live && !f->size());
    std::puts("MWH_MEMFD_HOST live_view_truncate_and_zeroed_tail_on_regrowth PASS");
}

static void seals() {
    scenario s;
    auto& t = s.table;
    assert(s.create(3) == 3 && t.dup(3) == 4 && !t.fcntl(4, 1, 0));
    auto* f = t.get(3)->memory;
    assert(t.get(3) == t.get(4) && !f->resize(page) && f->may_write());
    f->retain_view(true);
    f->retain_view(false);
    assert(t.fcntl(4, add_seals, 32) == -22);
    assert(t.fcntl(4, add_seals, file::write | file::grow) == -16 && !f->seals());
    assert(!t.fcntl(3, add_seals, file::future_write) && !f->may_write());
    assert(t.fcntl(4, get_seals, 0) == file::future_write && f->write_at(0, "x", 1) == -1);
    // FUTURE_WRITE preserves the already admitted writable view.
    *reinterpret_cast<u8*>(f->address(0)) = 42;
    u8 value = 0;
    assert(f->read_at(0, &value, 1) == 1 && value == 42);
    assert(t.fcntl(4, add_seals, file::write) == -16 && !f->release_view(true));
    assert(!t.fcntl(4, add_seals, file::write | file::grow | file::shrink));
    assert(f->resize(page + 1) == -1 && f->resize(page - 1) == -1 && !f->resize(page));
    assert(!t.fcntl(3, add_seals, file::seal) && t.fcntl(4, get_seals, 0) == 31);
    assert(t.fcntl(4, add_seals, 0) == -1 && !t.close(3) && !t.close(4));
    assert(live == 1 && f->active() && !f->release_view(false) && !live && !f->active());
    std::puts("MWH_MEMFD_HOST alias_seals_future_write_and_view_ceiling PASS");
}

static void transfer() {
    for (bool receive : {false, true}) {
        scenario s;
        auto& t = s.table;
        assert(s.create() == 3 && t.dup(3) == 4);
        auto* original = t.get(3);
        assert(original->memory->write_at(0, "x", 1) == 1 && t.seek(4, 1, 0) == 1);
        i32 pair[2]{}, fds[2]{3, 4};
        assert(!t.socketpair(1, 1, 0, addr(pair), copy_target));
        linux_rights held{};
        assert(!t.hold_rights(fds, 2, held));
        assert(t.get(pair[0])->socket_write(addr("!"), 1, 0, copy_target, held) == 1 && !held.count);
        assert(!t.close(3) && !t.close(4) && t.eventfd(0, 0) == 3 && t.get(3) != original);
        assert(original->references == 2 && live == 1);
        auto& reader = *t.get(pair[1]);
        if (receive) {
            const linux_rights* queued = nullptr;
            assert(reader.socket_peek(1, queued) == 1 && queued && queued->count == 2);
            assert(!t.plan_rights(*queued, 2, fds) && fds[0] == 4 && fds[1] == 7);
            assert(!t.install_rights(*queued, 2, fds, true) && !reader.socket_consume(1));
            assert(t.get(4) == original && t.get(7) == original && original->references == 2);
            assert(t.fcntl(4, 1, 0) == 1 && t.seek(7, 0, 1) == 1);
            assert(!t.fcntl(4, add_seals, file::write) && !t.get(7)->memory->may_write());
            assert(!t.close(4) && !t.close(7));
        }
        assert(!t.close(pair[1]) && !t.memory_file(1) && !live);
    }
    std::puts("MWH_MEMFD_HOST queued_rights_reuse_install_and_discard PASS");
}

static void pressure() {
    scenario s;
    auto& t = s.table;
    for (unsigned turn = 0; turn < 4; ++turn) {
        for (u32 i = 0; i < 32; ++i) {
            assert(s.create() == 3 + i);
            auto* f = t.get(3 + i)->memory;
            assert(f->slot() == i + 1 && !f->size() && !f->seals());
            assert(f->address(0) == addr(bytes) + u64{i} * file::capacity);
        }
        auto* first = t.memory_file(1);
        assert(!first->resize(page) && bytes[0] == 0);
        first->retain_view(true);
        assert(!t.close(3) && s.create() == -23 && !t.get(3));
        assert(t.memory_file(1) == first && !first->release_view(true) && !live);
        assert(s.create() == 3 && t.get(3)->memory->slot() == 1);
        for (u32 fd = 3; fd < 35; ++fd) assert(!t.close(fd));
    }
    std::puts("MWH_MEMFD_HOST all_slots_view_only_retention_and_reuse PASS");
}

static void failed_final_release() {
    for (bool queued : {false, true}) {
        linux_descriptors t{};
        t.init([](u32 handle) -> i64 { assert(handle == 42); return -5; });
        // Ordinary Files close errors are ignored when replacing an FD.
        assert(t.open(42, 0, 0) == 3 && t.dup2(1, 3) == 3 && !t.backing_failed());
        assert(!t.close(3));
        static unsigned failures;
        failures = 0;
        auto reject_release = [](u64 address, bool create) -> i64 {
            assert(address == addr(bytes));
            if (create) return 0;
            ++failures;
            return -12;
        };
        assert(t.memfd(2, addr(bytes), reject_release) == 3 && !t.memory_file(1)->resize(page));
        if (!queued) {
            assert(t.dup2(1, 3) == -4096);
        } else {
            i32 pair[2]{}, fd = 3;
            linux_rights held{};
            assert(!t.socketpair(1, 1, 0, addr(pair), copy_target) && !t.hold_rights(&fd, 1, held));
            assert(t.get(pair[0])->socket_write(addr("!"), 1, 0, copy_target, held) == 1);
            assert(!t.close(3) && !t.backing_failed() && !failures);
            assert(!t.close(pair[1]));
        }
        // No live FD remains for the rejected source release. The broker
        // must detect the failure before another reply or slot reuse.
        assert(t.backing_failed() && t.memory_file(1) && failures == 1);
        assert(t.close_all() == -4096 && t.backing_failed() && failures == 1);
    }
    std::puts("MWH_MEMFD_HOST final_release_failure_on_dup_and_discard PASS");
}

int main() {
    creation();
    growth();
    truncation();
    seals();
    transfer();
    pressure();
    failed_final_release();
}
'''


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--sanitize', action='store_true')
    args = parser.parse_args()
    compiler = shlex.split(os.environ.get('CXX', 'c++'))
    if not compiler:
        parser.error('CXX must name a compiler')
    with tempfile.TemporaryDirectory(prefix='xos_mwh_memfd_') as temporary:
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
