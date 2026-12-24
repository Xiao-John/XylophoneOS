// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include <errno.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <sys/eventfd.h>
#include <ucontext.h>
#include <unistd.h>
#include "signal_wait.h"

// The locked GNU headers omit linux/falloc.h, a dependency of fcntl.h.
enum { linux_fcntl = 72, linux_eventfd = 284, linux_eventfd2 = 290 };
enum { get_fd = 1, get_fl = 3, set_fl = 4, close_on_exec = 1, read_write = 2 };

static int take(int fd, eventfd_t expected) {
    eventfd_t value;
    return eventfd_read(fd, &value) == 0 && value == expected;
}

static int empty(int fd) {
    eventfd_t value;
    return eventfd_read(fd, &value) == -1 && errno == EAGAIN;
}

static int counters(void) {
    int original = (int)syscall(linux_eventfd, 3);
    if (original < 0 || !take(original, 3) || close(original)) return 1;
    if (syscall(linux_eventfd2, 0, 2) != -1 || errno != EINVAL) return 2;
    int fd = eventfd(2, EFD_NONBLOCK | EFD_CLOEXEC);
    int alias = dup(fd);
    if (fd < 0 || alias < 0 || syscall(linux_fcntl, fd, get_fd, 0) != close_on_exec ||
        syscall(linux_fcntl, alias, get_fd, 0) != 0 ||
        syscall(linux_fcntl, alias, get_fl, 0) != (read_write | EFD_NONBLOCK)) return 3;
    eventfd_t value = 5;
    if (write(fd, &value, 7) != -1 || errno != EINVAL ||
        read(fd, &value, 7) != -1 || errno != EINVAL ||
        eventfd_write(alias, UINT64_MAX) != -1 || errno != EINVAL ||
        eventfd_write(alias, 5) || !take(fd, 7) || !empty(alias)) return 4;
    if (eventfd_write(fd, UINT64_MAX - 1) || eventfd_write(alias, 1) != -1 || errno != EAGAIN ||
        close(fd) || !take(alias, UINT64_MAX - 1) || !empty(alias) || close(alias)) return 5;
    puts("MWH_EVENTFD_COUNTER_PASS");

    fd = eventfd(2, EFD_NONBLOCK | EFD_SEMAPHORE);
    if (fd < 0 || !take(fd, 1) || eventfd_write(fd, 2) || !take(fd, 1) ||
        !take(fd, 1) || !take(fd, 1) || !empty(fd) || close(fd)) return 6;
    puts("MWH_EVENTFD_SEMAPHORE_PASS");
    return 0;
}

enum scenario { reader, writer, reuse, interrupt, restart };
struct trial {
    const char *name;
    enum scenario mode;
    eventfd_t expected, value;
    int fd, tid;
    long result;
    atomic_uint ready, handled, done;
};

static struct trial trials[] = {
    {.name = "READ", .mode = reader, .expected = 11},
    {.name = "WRITE", .mode = writer, .expected = 13},
    {.name = "REUSE", .mode = reuse, .expected = 17},
    {.name = "EINTR", .mode = interrupt},
    {.name = "RESTART", .mode = restart, .expected = 19},
};
static _Thread_local struct trial *active;

static void handle(int number, siginfo_t *info, void *opaque) {
    struct trial *trial = active;
    if (!trial) return;
    const greg_t *registers = ((ucontext_t *)opaque)->uc_mcontext.gregs;
    // A restarted x86-64 read has syscall number 0 restored in RAX.
    if (number != SIGUSR1 || info->si_code != SI_TKILL ||
        registers[REG_RAX] != (trial->mode == restart ? 0 : -EINTR) ||
        (int)registers[REG_RDI] != trial->fd ||
        (uintptr_t)registers[REG_RSI] != (uintptr_t)&trial->value ||
        registers[REG_RDX] != (greg_t)sizeof(trial->value)) {
        atomic_store_explicit(&trial->handled, 99, memory_order_release);
        return;
    }
    atomic_fetch_add_explicit(&trial->handled, 1, memory_order_release);
}

static void *worker(void *argument) {
    struct trial *trial = argument;
    active = trial;
    trial->tid = gettid();
    if (trial->mode == writer) trial->value = trial->expected;
    atomic_store_explicit(&trial->ready, 1, memory_order_release);
    // One libc call. A second park must come from the signal return path.
    ssize_t count = trial->mode == writer ? write(trial->fd, &trial->value, sizeof(trial->value))
                                          : read(trial->fd, &trial->value, sizeof(trial->value));
    trial->result = count < 0 ? -errno : count;
    atomic_store_explicit(&trial->done, 1, memory_order_release);
    return NULL;
}

static int run_trial(struct trial *trial, const pthread_attr_t *attributes) {
    const int signaled = trial->mode == interrupt || trial->mode == restart;
    if (signaled) {
        struct sigaction action = {0};
        action.sa_sigaction = handle;
        action.sa_flags = SA_SIGINFO | (trial->mode == restart ? SA_RESTART : 0);
        if (sigemptyset(&action.sa_mask) || sigaction(SIGUSR1, &action, NULL)) return 1;
    }
    trial->fd = eventfd(0, 0);
    int peer = dup(trial->fd);
    if (trial->fd < 0 || peer < 0 ||
        (trial->mode == writer && eventfd_write(peer, UINT64_MAX - 1))) return 2;
    pthread_t thread;
    if (pthread_create(&thread, attributes, worker, trial) || !wait_for_value(&trial->ready, 1) ||
        !allow_worker_to_park() || atomic_load(&trial->done)) return 3;
    if (trial->mode == reuse) {
        // The blocked read owns the old description. Recycle only its slot.
        if (close(trial->fd) || eventfd(23, EFD_NONBLOCK) != trial->fd) return 4;
    }
    if (signaled) {
        if (pthread_kill(thread, SIGUSR1) || !wait_for_value(&trial->handled, 1)) return 5;
        if (trial->mode == restart && (!allow_worker_to_park() || atomic_load(&trial->done))) return 6;
    }
    if (trial->mode == writer) {
        if (!take(peer, UINT64_MAX - 1)) return 7;
    } else if (trial->mode != interrupt && eventfd_write(peer, trial->expected)) return 8;

    void *status = NULL;
    if (!wait_for_value(&trial->done, 1) || pthread_join(thread, &status) || status ||
        atomic_load(&trial->handled) != (unsigned)signaled ||
        trial->result != (trial->mode == interrupt ? -EINTR : 8) ||
        trial->value != trial->expected) return 9;
    if (syscall(linux_fcntl, peer, set_fl, EFD_NONBLOCK) ||
        (trial->mode == writer && !take(peer, trial->expected)) || !empty(peer) ||
        (trial->mode == reuse && (!take(trial->fd, 23) || !empty(trial->fd))) ||
        close(peer) || close(trial->fd)) return 10;
    printf("MWH_EVENTFD_%s_PASS %d %ld %llu\n", trial->name, trial->tid,
           trial->result, (unsigned long long)trial->value);
    return 0;
}

int main(void) {
    int error = counters();
    if (error) return error;
    pthread_attr_t attributes;
    if (pthread_attr_init(&attributes) || pthread_attr_setstacksize(&attributes, 128 * 1024)) return 7;
    for (unsigned i = 0; i < sizeof(trials) / sizeof(trials[0]); ++i) {
        error = run_trial(&trials[i], &attributes);
        if (error) {
            printf("MWH_EVENTFD_FAIL %s %d\n", trials[i].name, error);
            return 20 * (int)(i + 1) + error;
        }
    }
    if (pthread_attr_destroy(&attributes)) return 120;
    puts("MWH_EVENTFD_PROBE_PASS");
    return 0;
}
