// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#pragma once
#include <cstdlib>
#include <cstdio>
#include <cerrno>
#include <fcntl.h>
#include <xos/resource_capacity.h>

#define capacity_check(expression) do { if (!(expression)) { \
    std::printf("capacity check failed at %s:%d: %s\n", __FILE__, __LINE__, #expression); std::abort(); \
} } while (false)

// Runs against the production native or glibc FD runtime and the real Files
// service/FatFs. Only the IPC trap and one allocator call are interposed.
template<class Runtime> void descriptor_capacity_cases() {
    const int seed = static_cast<int>(Runtime::open("/capseed", O_CREAT | O_TRUNC | O_RDWR));
    capacity_check(seed >= 0);
    capacity_check(Runtime::write(seed, "keep", 4) == 4);
    const int high = XOS_DESCRIPTOR_CAPACITY - 1;
    Runtime::fail_allocation(true);
    capacity_check(Runtime::dup_to(seed, high) == -ENOMEM);
    Runtime::fail_allocation(false);
    capacity_check(Runtime::flags(seed, F_GETFD, 0) == 0);
    capacity_check(Runtime::flags(high, F_GETFD, 0) == -EBADF);
    capacity_check(Runtime::dup_to(seed, high) == high);
    capacity_check(Runtime::flags(high, F_SETFD, FD_CLOEXEC) == 0);
    capacity_check(Runtime::flags(high, F_GETFD, 0) == FD_CLOEXEC);
    capacity_check(Runtime::flags(seed, F_GETFD, 0) == 0);
    capacity_check(Runtime::seek(high, 0) == 0);
    char bytes[4]{};
    capacity_check(Runtime::read(seed, bytes, 2) == 2 && bytes[0] == 'k' && bytes[1] == 'e');
    capacity_check(Runtime::read(high, bytes, 2) == 2 && bytes[0] == 'e' && bytes[1] == 'p');
    capacity_check(Runtime::close(high) == 0);
    std::puts("PASS capacity high_fd_alias_cloexec_and_failed_growth");

    int held[32]{};
    int held_count = 0;
    Runtime::fail_allocation(true);
    for (;;) {
        const long opened = Runtime::open("/capseed", O_RDONLY);
        if (opened < 0) { capacity_check(opened == -ENOMEM); break; }
        capacity_check(held_count < 32);
        held[held_count++] = static_cast<int>(opened);
    }
    capacity_check(held_count >= 28);
    capacity_check(Runtime::open("/capseed", O_TRUNC | O_RDWR) == -ENOMEM);
    Runtime::fail_allocation(false);
    for (int i = 0; i < held_count; ++i) capacity_check(Runtime::close(held[i]) == 0);
    capacity_check(Runtime::seek(seed, 0) == 0 && Runtime::read(seed, bytes, 4) == 4);
    capacity_check(bytes[0] == 'k' && bytes[1] == 'e' && bytes[2] == 'e' && bytes[3] == 'p');
    std::puts("PASS capacity object_growth_failure_before_destructive_open");

    // Populate genuinely different inodes and open descriptions, crossing both
    // the old local object table and the old FatFs lock budget of 32.
    constexpr int independent_count = XOS_DESCRIPTOR_CAPACITY == 512 ? 508 : 48;
    int independent[independent_count]{};
    for (int i = 0; i < independent_count; ++i) {
        char path[24]; std::snprintf(path, sizeof(path), "/cap%02d", i);
        independent[i] = static_cast<int>(Runtime::open(path, O_CREAT | O_TRUNC | O_RDWR | O_CLOEXEC));
        capacity_check(independent[i] >= 0 && independent[i] != seed);
        const char value = static_cast<char>('A' + i % 26);
        capacity_check(Runtime::write(independent[i], &value, 1) == 1);
    }
    for (int i = 0; i < independent_count; ++i) {
        char value = 0;
        capacity_check(Runtime::seek(independent[i], 0) == 0);
        capacity_check(Runtime::read(independent[i], &value, 1) == 1 && value == 'A' + i % 26);
        capacity_check(Runtime::flags(independent[i], F_GETFD, 0) == FD_CLOEXEC);
        capacity_check(Runtime::close(independent[i]) == 0);
        // The historical host fixture uses a FAT16 root with 512 directory
        // entries. Release these test names before unrelated lifecycle cases.
        char path[24]; std::snprintf(path, sizeof(path), "/cap%02d", i);
        capacity_check(Runtime::remove(path) == 0);
    }
    std::printf("PASS capacity %d_distinct_open_descriptions_read_write_close\n", independent_count);

    int aliases[XOS_DESCRIPTOR_CAPACITY]{};
    int count = 0;
    for (;;) {
        const long alias = Runtime::duplicate(seed);
        if (alias < 0) { capacity_check(alias == -EMFILE); break; }
        capacity_check(count < XOS_DESCRIPTOR_CAPACITY);
        aliases[count++] = static_cast<int>(alias);
    }
    capacity_check(count >= XOS_DESCRIPTOR_CAPACITY - 4);
    capacity_check(Runtime::open("/capseed", O_TRUNC | O_RDWR) == -EMFILE);
    capacity_check(Runtime::dup_to(seed, XOS_DESCRIPTOR_CAPACITY) == -EBADF);
    for (int i = 0; i < count; ++i) capacity_check(Runtime::close(aliases[i]) == 0);
    capacity_check(Runtime::seek(seed, 0) == 0 && Runtime::read(seed, bytes, 4) == 4);
    capacity_check(bytes[0] == 'k' && bytes[1] == 'e' && bytes[2] == 'e' && bytes[3] == 'p');
    capacity_check(Runtime::close(seed) == 0);
    const int reused = static_cast<int>(Runtime::open("/capseed", O_RDONLY));
    capacity_check(reused == seed && Runtime::close(reused) == 0);
    std::puts("PASS capacity exhaustion_preserves_file_and_slots_reuse");
}

#undef capacity_check
