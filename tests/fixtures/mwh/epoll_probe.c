// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include <errno.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <sys/epoll.h>
#include <sys/eventfd.h>
#include <ucontext.h>
#include <unistd.h>
#include "signal_wait.h"

// Exercise the original x86-64 creation syscall even on libc versions that
// implement epoll_create via epoll_create1. The locked headers omit linux/falloc.h.
enum { linux_epoll_create = 213, linux_fcntl = 72, get_fd = 1, close_on_exec = 1 };
static const uint64_t first = UINT64_C(0xfedcba9801234567);
static const uint64_t second = UINT64_C(0x7654321001234567);

static int control(int ep, int operation, int fd, uint32_t mask, uint64_t key) {
    struct epoll_event event = {.events = mask, .data.u64 = key};
    return epoll_ctl(ep, operation, fd, &event);
}

static int take(int fd, eventfd_t expected) {
    eventfd_t value;
    return !eventfd_read(fd, &value) && value == expected;
}

static int readable(int ep, int expected) {
    struct pollfd item = {ep, POLLIN, POLLERR};
    return poll(&item, 1, 0) == expected && item.revents == (expected ? POLLIN : 0);
}

static int empty(int ep) {
    struct epoll_event event;
    return epoll_wait(ep, &event, 1, 0) == 0;
}

static int one(int ep, uint32_t mask, uint64_t key) {
    struct epoll_event event;
    return epoll_wait(ep, &event, 1, 0) == 1 && event.events == mask && event.data.u64 == key;
}

static int both(int ep, int separate) {
    struct epoll_event events[2];
    if (separate) {
        if (epoll_wait(ep, &events[0], 1, 0) != 1 || epoll_wait(ep, &events[1], 1, 0) != 1) return 0;
    } else if (epoll_wait(ep, events, 2, 0) != 2) return 0;
    uint64_t a = events[0].data.u64, b = events[1].data.u64;
    return events[0].events == EPOLLIN && events[1].events == EPOLLIN &&
           ((a == first && b == second) || (a == second && b == first));
}

static int level(void) {
    if (syscall(linux_epoll_create, 0) != -1 || errno != EINVAL) return 1;
    int ep = (int)syscall(linux_epoll_create, 1);
    int a = eventfd(1, EFD_NONBLOCK), b = eventfd(2, EFD_NONBLOCK);
    if (ep < 0 || a < 0 || b < 0 || syscall(linux_fcntl, ep, get_fd, 0) || !readable(ep, 0)) return 2;
    if (control(ep, EPOLL_CTL_MOD, a, EPOLLIN, first) != -1 || errno != ENOENT ||
        epoll_ctl(ep, EPOLL_CTL_DEL, a, NULL) != -1 || errno != ENOENT ||
        control(ep, EPOLL_CTL_ADD, a, EPOLLIN, first) ||
        control(ep, EPOLL_CTL_ADD, a, EPOLLIN, second) != -1 || errno != EEXIST ||
        control(ep, EPOLL_CTL_ADD, b, EPOLLIN, second)) return 3;
    // Both stay ready. A one-event buffer must rotate before repeating.
    if (!readable(ep, 1) || !both(ep, 1) || !both(ep, 0) ||
        epoll_ctl(ep, EPOLL_CTL_DEL, a, NULL) || epoll_ctl(ep, EPOLL_CTL_DEL, b, NULL) ||
        !empty(ep) || !take(a, 1) || !take(b, 2) || close(a) || close(b) || close(ep)) return 4;
    puts("MWH_EPOLL_LEVEL_PASS");
    return 0;
}

static int transitions(int ep) {
    int fd = eventfd(0, EFD_NONBLOCK);
    // A new write notifies an edge subscriber even if the counter is nonzero.
    if (fd < 0 || control(ep, EPOLL_CTL_ADD, fd, EPOLLIN | EPOLLET, first) ||
        eventfd_write(fd, 7) || !readable(ep, 1) || !one(ep, EPOLLIN, first) ||
        !readable(ep, 0) || !empty(ep) || eventfd_write(fd, 5) ||
        !one(ep, EPOLLIN, first) || !empty(ep) || !take(fd, 12)) return 7;
    if (control(ep, EPOLL_CTL_MOD, fd, EPOLLOUT | EPOLLET, second) ||
        !one(ep, EPOLLOUT, second) || !empty(ep) || eventfd_write(fd, UINT64_MAX - 1) ||
        !empty(ep) || !take(fd, UINT64_MAX - 1) || !one(ep, EPOLLOUT, second) || !empty(ep)) return 8;
    puts("MWH_EPOLL_EDGE_PASS");

    if (control(ep, EPOLL_CTL_MOD, fd, EPOLLIN | EPOLLONESHOT, first) ||
        eventfd_write(fd, 2) || !one(ep, EPOLLIN, first) || eventfd_write(fd, 3) ||
        !empty(ep) || !readable(ep, 0) ||
        control(ep, EPOLL_CTL_MOD, fd, EPOLLIN | EPOLLONESHOT, second) ||
        !one(ep, EPOLLIN, second) || !empty(ep) || !take(fd, 5) ||
        epoll_ctl(ep, EPOLL_CTL_DEL, fd, NULL) || close(fd)) return 9;
    puts("MWH_EPOLL_ONESHOT_PASS");
    return 0;
}

struct trial {
    int ep, tid, result;
    struct epoll_event event;
    atomic_uint ready, done;
    atomic_uint *completed;
    volatile sig_atomic_t handled;
};
static _Thread_local struct trial *active;

static void handle(int number, siginfo_t *info, void *opaque) {
    struct trial *trial = active;
    if (!trial) return;
    const greg_t *registers = ((ucontext_t *)opaque)->uc_mcontext.gregs;
    if (number != SIGUSR1 || info->si_code != SI_TKILL || registers[REG_RAX] != -EINTR ||
        (int)registers[REG_RDI] != trial->ep ||
        (uintptr_t)registers[REG_RSI] != (uintptr_t)&trial->event || (int)registers[REG_RDX] != 1)
        trial->handled = 99;
    else ++trial->handled;
}

static void *worker(void *argument) {
    struct trial *trial = argument;
    active = trial;
    trial->tid = gettid();
    atomic_store_explicit(&trial->ready, 1, memory_order_release);
    int result = epoll_wait(trial->ep, &trial->event, 1, 5000);
    trial->result = result < 0 ? -errno : result;
    atomic_store_explicit(&trial->done, 1, memory_order_release);
    if (trial->completed) atomic_fetch_add_explicit(trial->completed, 1, memory_order_release);
    return NULL;
}

static int run_wait(struct trial *trial, const pthread_attr_t *attributes, int sender) {
    pthread_t thread;
    if (pthread_create(&thread, attributes, worker, trial) || !wait_for_value(&trial->ready, 1) ||
        !allow_worker_to_park() || atomic_load(&trial->done)) return 0;
    if (sender < 0 ? pthread_kill(thread, SIGUSR1) : eventfd_write(sender, 17)) return 0;
    void *status = NULL;
    if (!wait_for_value(&trial->done, 1) || pthread_join(thread, &status) || status) return 0;
    if (sender < 0) return trial->result == -EINTR && trial->handled == 1;
    return trial->result == 1 && !trial->handled &&
           trial->event.events == EPOLLIN && trial->event.data.u64 == first;
}

static int two_waiters(int ep, int fd, const pthread_attr_t *attributes) {
    pthread_t threads[2];
    atomic_uint completed = 0;
    struct trial trials[2] = {{.ep = ep, .completed = &completed}, {.ep = ep, .completed = &completed}};
    if (control(ep, EPOLL_CTL_MOD, fd, EPOLLIN | EPOLLONESHOT, first)) return 0;
    for (int i = 0; i < 2; ++i)
        if (pthread_create(&threads[i], attributes, worker, &trials[i]) ||
            !wait_for_value(&trials[i].ready, 1)) return 0;
    // Keep the counter readable. Only the MOD below may deliver another event.
    if (!allow_worker_to_park() || atomic_load(&completed) || eventfd_write(fd, 29) ||
        !wait_for_value(&completed, 1) || !allow_worker_to_park() || atomic_load(&completed) != 1)
        return 0;
    const int winner = atomic_load_explicit(&trials[0].done, memory_order_acquire) ? 0 : 1;
    if (control(ep, EPOLL_CTL_MOD, fd, EPOLLIN | EPOLLONESHOT, second) ||
        !wait_for_value(&completed, 2)) return 0;
    for (int i = 0; i < 2; ++i) {
        void *status = NULL;
        if (pthread_join(threads[i], &status) || status || trials[i].result != 1 || trials[i].handled ||
            trials[i].event.events != EPOLLIN || trials[i].event.data.u64 != (i == winner ? first : second))
            return 0;
    }
    if (!take(fd, 29)) return 0;
    printf("MWH_EPOLL_RACE_PASS %d %d\n", trials[winner].tid, trials[1-winner].tid);
    return 1;
}

int main(void) {
    int error = level();
    if (error) return error;
    if (epoll_create1(1) != -1 || errno != EINVAL) return 5;
    int ep = epoll_create1(EPOLL_CLOEXEC);
    if (ep < 0 || syscall(linux_fcntl, ep, get_fd, 0) != close_on_exec) return 6;
    error = transitions(ep);
    if (error) return error;

    int original = eventfd(0, EFD_NONBLOCK);
    int alias = dup(original);
    if (original < 0 || alias < 0 ||
        control(ep, EPOLL_CTL_ADD, original, EPOLLIN, first) ||
        control(ep, EPOLL_CTL_ADD, alias, EPOLLIN, second) ||
        eventfd_write(original, 11) || !both(ep, 0) || !take(alias, 11) ||
        epoll_ctl(ep, EPOLL_CTL_DEL, alias, NULL) || close(original)) return 10;
    // Reuse the number before starting any wait. The old description remains
    // registered under that number until its last open alias disappears.
    int replacement = eventfd(0, EFD_NONBLOCK);
    if (replacement != original || control(ep, EPOLL_CTL_MOD, replacement, EPOLLIN, second) != -1 ||
        errno != ENOENT || control(ep, EPOLL_CTL_ADD, replacement, EPOLLIN, second)) return 11;
    struct epoll_event event;
    const uint64_t start = monotonic_ns();
    if (!start || epoll_wait(ep, &event, 1, 80)) return 12;
    const uint64_t end = monotonic_ns();
    if (end < start || end - start < 80000000) return 13;
    printf("MWH_EPOLL_TIMEOUT_PASS %llu\n", (unsigned long long)(end - start));

    pthread_attr_t attributes;
    struct trial wake = {.ep = ep}, interrupted = {.ep = ep};
    if (pthread_attr_init(&attributes) || pthread_attr_setstacksize(&attributes, 128 * 1024) ||
        !run_wait(&wake, &attributes, alias)) return 14;
    printf("MWH_EPOLL_WAKE_PASS %d %d\n", wake.tid, wake.result);
    // The old counter still holds 17, so losing readiness tests final close.
    if (close(alias) || !readable(ep, 0) || !empty(ep) || eventfd_write(replacement, 19) ||
        !one(ep, EPOLLIN, second) || !take(replacement, 19)) return 15;
    puts("MWH_EPOLL_REUSE_PASS");

    struct sigaction action = {0};
    action.sa_sigaction = handle;
    action.sa_flags = SA_SIGINFO | SA_RESTART;
    if (sigemptyset(&action.sa_mask) || sigaction(SIGUSR1, &action, NULL) ||
        !run_wait(&interrupted, &attributes, -1)) return 16;
    printf("MWH_EPOLL_EINTR_PASS %d %d\n", interrupted.tid, interrupted.result);
    if (!two_waiters(ep, replacement, &attributes) ||
        pthread_attr_destroy(&attributes) || epoll_ctl(ep, EPOLL_CTL_DEL, replacement, NULL) ||
        close(replacement) || close(ep)) return 17;
    puts("MWH_EPOLL_PROBE_PASS");
    return 0;
}
