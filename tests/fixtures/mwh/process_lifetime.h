// SPDX-License-Identifier: LicenseRef-MITNC-1.0
// Included by process_probe.c after its Linux syscall and marker helpers.
#include <sys/mman.h>
#include <time.h>

enum { linux_private_anonymous = 0x22, page_size = 4096 };

static int process_memory(void) {
    volatile unsigned char *pages = mmap(NULL, 2 * page_size, PROT_READ | PROT_WRITE,
                                         linux_private_anonymous, -1, 0);
    if (pages == MAP_FAILED) return 80;
    pages[0] = 0x35;
    pages[page_size] = 0x61;
    if (mprotect((void *)(pages + page_size), page_size, PROT_NONE)) return 81;
    pid_t pid = (pid_t)syscall(nr_fork);
    if (pid < 0) return 82;
    if (!pid) {
        if (pages[0] != 0x35 || mprotect((void *)(pages + page_size), page_size, PROT_READ) ||
            pages[page_size] != 0x61) _exit(83);
        pages[0] = 0x52;
        if (munmap((void *)pages, 2 * page_size)) _exit(84);
        // More entries than a single 4-KiB ledger page can hold.
        const size_t bytes = 160 * page_size;
        volatile unsigned char *extra = mmap(NULL, bytes, PROT_READ | PROT_WRITE,
                                             linux_private_anonymous, -1, 0);
        if (extra == MAP_FAILED) _exit(85);
        extra[bytes - 1] = 0x73;
        if (extra[0] || extra[bytes - 1] != 0x73 || munmap((void *)extra, bytes)) _exit(86);
        _exit(37);
    }
    int status;
    if (collect(pid, &status, 0) != pid || !exited(status, 37) || pages[0] != 0x35 ||
        mprotect((void *)(pages + page_size), page_size, PROT_READ | PROT_WRITE) ||
        pages[page_size] != 0x61 || munmap((void *)pages, 2 * page_size)) return 87;
    return !mark("MWH_PROCESS_MEMORY_PASS\n");
}

static int process_fault(void) {
    volatile unsigned char *guard = mmap(NULL, page_size, PROT_NONE, linux_private_anonymous, -1, 0);
    if (guard == MAP_FAILED) return 90;
    pid_t pid = (pid_t)syscall(nr_fork);
    if (pid < 0) return 91;
    if (!pid) {
        (void)*guard;
        _exit(92);
    }
    int status;
    if (collect(pid, &status, 0) != pid || !WIFSIGNALED(status) || WTERMSIG(status) != SIGSEGV ||
        munmap((void *)guard, page_size)) return 93;
    return !mark("MWH_PROCESS_FAULT_PASS\n");
}

static int process_orphan(void) {
    int ready[2];
    if (pipe(ready)) return 100;
    pid_t pid = (pid_t)syscall(nr_fork);
    if (pid < 0) return 101;
    if (!pid) {
        if (close(ready[0]) || write(ready[1], "r", 1) != 1) _exit(102);
        pause();
        _exit(103);
    }
    char value;
    if (close(ready[1]) || read(ready[0], &value, 1) != 1 || value != 'r' || close(ready[0])) return 104;
    const struct timespec settle = {0, 20000000};
    if (nanosleep(&settle, NULL) || collect(pid, NULL, WNOHANG) != 0) return 105;
    // The parent is PID 1. Leaving this launch must also release the parked
    // child, with no Linux wait and no leaked native completion.
    return !mark("MWH_PROCESS_ORPHAN_PASS\n");
}

static int process_long_wait(void) {
    struct timespec before, after;
    if (clock_gettime(CLOCK_MONOTONIC, &before)) return 110;
    pid_t pid = fork();
    if (pid < 0) return 111;
    if (!pid) {
        const struct timespec interval = {32, 0};
        _exit(nanosleep(&interval, NULL) ? 112 : 37);
    }
    int status;
    if (collect(pid, &status, 0) != pid || !exited(status, 37) || clock_gettime(CLOCK_MONOTONIC, &after))
        return 113;
    const int64_t elapsed = (after.tv_sec - before.tv_sec) * INT64_C(1000000000) +
                            after.tv_nsec - before.tv_nsec;
    if (elapsed < INT64_C(32000000000)) return 114;
    return !mark("MWH_PROCESS_LONG_PASS\n");
}
