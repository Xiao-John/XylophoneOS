// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include <errno.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <sys/eventfd.h>
#include <ucontext.h>
#include <unistd.h>
#include "signal_wait.h"

// GNU fcntl.h requires linux/falloc.h, outside the locked input set.
enum { linux_openat = 257, at_fdcwd = -100 };

static int take(int fd, eventfd_t expected) {
    eventfd_t value;
    return eventfd_read(fd, &value) == 0 && value == expected;
}

static int immediate_and_timed(const char *path) {
    int fd = eventfd(0, EFD_NONBLOCK);
    int alias = dup(fd);
    int file = (int)syscall(linux_openat, at_fdcwd, path, 0, 0);
    int closed = dup(fd);
    if (fd < 0 || alias < 0 || file < 0 || closed < 0 || close(closed)) return 1;
    struct pollfd mixed[] = {
        {-1, POLLIN, POLLERR}, {closed, 0, POLLERR}, {file, POLLIN | POLLOUT, POLLERR},
        {fd, POLLIN, POLLERR}, {alias, POLLIN | POLLOUT, POLLERR}
    };
    unsigned char magic;
    if (poll(mixed, 5, 0) != 3 || mixed[0].revents || mixed[1].revents != POLLNVAL ||
        mixed[2].revents != (POLLIN | POLLOUT) || mixed[3].revents || mixed[4].revents != POLLOUT ||
        read(file, &magic, 1) != 1 || magic != 0x7f || close(file)) return 2;
    puts("MWH_POLL_MIXED_PASS");

    // Count ready entries even when descriptor numbers or descriptions repeat.
    struct pollfd items[] = {
        {fd, POLLIN, 0}, {fd, POLLIN, 0}, {alias, POLLIN | POLLOUT, 0}, {alias, POLLOUT, 0}
    };
    if (eventfd_write(alias, 9) || poll(items, 4, 0) != 4 ||
        items[0].revents != POLLIN || items[1].revents != POLLIN ||
        items[2].revents != (POLLIN | POLLOUT) || items[3].revents != POLLOUT || !take(fd, 9)) return 3;
    if (eventfd_write(fd, UINT64_MAX - 1) || poll(items, 4, 0) != 3 ||
        items[0].revents != POLLIN || items[1].revents != POLLIN ||
        items[2].revents != POLLIN || items[3].revents || !take(alias, UINT64_MAX - 1)) return 4;
    if (poll(items, 4, 0) != 2 || items[0].revents || items[1].revents ||
        items[2].revents != POLLOUT || items[3].revents != POLLOUT) return 5;
    puts("MWH_POLL_COUNTER_PASS");

    struct pollfd empty = {fd, POLLIN, POLLERR};
    if (poll(&empty, 1, 0) || empty.revents || poll(NULL, 0, 0)) return 6;
    empty.revents = POLLERR;
    const uint64_t start = monotonic_ns();
    if (!start || poll(&empty, 1, 80) || empty.revents || empty.fd != fd || empty.events != POLLIN) return 7;
    const uint64_t middle = monotonic_ns();
    if (middle < start || middle - start < 80000000 || poll(NULL, 0, 40)) return 8;
    const uint64_t end = monotonic_ns();
    if (end < middle || end - middle < 40000000 || close(alias) || close(fd)) return 9;
    printf("MWH_POLL_TIMEOUT_PASS %llu %llu\n", (unsigned long long)(middle - start),
           (unsigned long long)(end - middle));
    return 0;
}

enum scenario { await_read, await_write, interrupt_poll };
struct trial {
    const char *name;
    enum scenario mode;
    struct pollfd items[2];
    int tid, result;
    atomic_uint ready, done;
    volatile sig_atomic_t handled;
};

static struct trial trials[] = {
    {.name = "READ", .mode = await_read},
    {.name = "WRITE", .mode = await_write},
    {.name = "EINTR", .mode = interrupt_poll},
};
static _Thread_local struct trial *active;

static void handle(int number, siginfo_t *info, void *opaque) {
    struct trial *trial = active;
    if (!trial) return;
    const greg_t *registers = ((ucontext_t *)opaque)->uc_mcontext.gregs;
    if (number != SIGUSR1 || info->si_code != SI_TKILL || registers[REG_RAX] != -EINTR ||
        (uintptr_t)registers[REG_RDI] != (uintptr_t)trial->items || registers[REG_RSI] != 1)
        trial->handled = 99;
    else ++trial->handled;
}

static void *worker(void *argument) {
    struct trial *trial = argument;
    active = trial;
    trial->tid = gettid();
    nfds_t count = trial->mode == await_read ? 2 : 1;
    atomic_store_explicit(&trial->ready, 1, memory_order_release);
    int result = poll(trial->items, count, 2000);
    trial->result = result < 0 ? -errno : result;
    atomic_store_explicit(&trial->done, 1, memory_order_release);
    return NULL;
}

static int run_trial(struct trial *trial, const pthread_attr_t *attributes) {
    int fd = eventfd(0, EFD_NONBLOCK);
    int peer = dup(fd);
    if (fd < 0 || peer < 0 ||
        (trial->mode == await_write && eventfd_write(peer, UINT64_MAX - 1))) return 1;
    // Only the original slot is polled. Changes arrive through its alias.
    short events = trial->mode == await_write ? POLLOUT : POLLIN;
    trial->items[0] = trial->items[1] = (struct pollfd){fd, events, POLLERR};
    pthread_t thread;
    if (pthread_create(&thread, attributes, worker, trial) || !wait_for_value(&trial->ready, 1) ||
        !allow_worker_to_park() || atomic_load(&trial->done)) return 2;
    if (trial->mode == await_read) {
        if (eventfd_write(peer, 37)) return 3;
    } else if (trial->mode == await_write) {
        if (!take(peer, UINT64_MAX - 1)) return 4;
    } else if (pthread_kill(thread, SIGUSR1)) return 5;
    void *status = NULL;
    if (!wait_for_value(&trial->done, 1) || pthread_join(thread, &status) || status) return 6;
    if (trial->mode == await_read) {
        if (trial->result != 2 || trial->items[0].revents != POLLIN ||
            trial->items[1].revents != POLLIN || !take(peer, 37)) return 7;
    } else if (trial->mode == await_write) {
        if (trial->result != 1 || trial->items[0].revents != POLLOUT ||
            eventfd_write(fd, 41) || !take(peer, 41)) return 8;
    } else if (trial->result != -EINTR || trial->handled != 1) return 9;
    if (close(peer) || close(fd)) return 10;
    printf("MWH_POLL_%s_PASS %d %d\n", trial->name, trial->tid, trial->result);
    return 0;
}

int main(int argc, char **argv) {
    int error = immediate_and_timed(argc == 2 ? argv[1] : "/bin/true");
    if (error) return error;
    struct sigaction action = {0};
    action.sa_sigaction = handle;
    action.sa_flags = SA_SIGINFO | SA_RESTART;
    pthread_attr_t attributes;
    if (sigemptyset(&action.sa_mask) || sigaction(SIGUSR1, &action, NULL) ||
        pthread_attr_init(&attributes) || pthread_attr_setstacksize(&attributes, 128 * 1024)) return 10;
    for (unsigned i = 0; i < sizeof(trials) / sizeof(trials[0]); ++i) {
        error = run_trial(&trials[i], &attributes);
        if (error) {
            printf("MWH_POLL_FAIL %s %d\n", trials[i].name, error);
            return 20 * (int)(i + 1) + error;
        }
    }
    if (pthread_attr_destroy(&attributes)) return 90;
    puts("MWH_POLL_PROBE_PASS");
    return 0;
}
