// SPDX-License-Identifier: LicenseRef-MITNC-1.0
// The locked headers omit asm/socket.h, pulled in by GNU socket extensions.
#undef _GNU_SOURCE
#define _POSIX_C_SOURCE 200809L
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <sys/epoll.h>
#include <sys/eventfd.h>
#include <sys/socket.h>
#include <unistd.h>
#include "signal_wait.h"

extern pid_t gettid(void);

static int mixed_readiness(int sender, int receiver, int counter) {
    int ep = epoll_create1(EPOLL_CLOEXEC);
    const uint64_t stream_key = UINT64_C(0x1234567800000001);
    const uint64_t counter_key = UINT64_C(0xabcdef0100000001);
    struct epoll_event stream = {.events = EPOLLIN, .data.u64 = stream_key};
    struct epoll_event count = {.events = EPOLLIN, .data.u64 = counter_key};
    struct epoll_event ready[2];
    struct pollfd items[] = {{receiver, POLLIN, POLLERR}, {counter, POLLIN, POLLERR}};
    if (ep < 0 || epoll_ctl(ep, EPOLL_CTL_ADD, receiver, &stream) ||
        epoll_ctl(ep, EPOLL_CTL_ADD, counter, &count) ||
        poll(items, 2, 0) || items[0].revents || items[1].revents || epoll_wait(ep, ready, 2, 0))
        return 0;
    if (write(sender, "abc", 3) != 3 || eventfd_write(counter, 7) ||
        poll(items, 2, 0) != 2 || items[0].revents != POLLIN || items[1].revents != POLLIN ||
        epoll_wait(ep, ready, 2, 0) != 2 || ready[0].events != EPOLLIN || ready[1].events != EPOLLIN)
        return 0;
    uint64_t a = ready[0].data.u64, b = ready[1].data.u64;
    if (!((a == stream_key && b == counter_key) || (a == counter_key && b == stream_key))) return 0;
    eventfd_t value;
    char bytes[3];
    return !eventfd_read(counter, &value) && value == 7 && epoll_wait(ep, ready, 2, 0) == 1 &&
           ready[0].events == EPOLLIN && ready[0].data.u64 == stream_key &&
           read(receiver, bytes, sizeof(bytes)) == 3 && !memcmp(bytes, "abc", 3) &&
           !poll(items, 2, 0) && !items[0].revents && !items[1].revents &&
           !epoll_wait(ep, ready, 2, 0) && !close(ep);
}

static volatile sig_atomic_t pipe_count;
static void pipe_handler(int number) {
    if (number == SIGPIPE) ++pipe_count;
}

static int stream_pair(void) {
    int pair[2];
    if (socketpair(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0, pair)) return 1;
    int sender = dup(pair[0]), receiver = pair[1];
    if (sender < 0 || fcntl(pair[0], F_GETFD) != FD_CLOEXEC || fcntl(receiver, F_GETFD) != FD_CLOEXEC ||
        fcntl(sender, F_GETFD) || fcntl(sender, F_GETFL) != (O_RDWR | O_NONBLOCK) ||
        fcntl(sender, F_SETFL, 0) || fcntl(pair[0], F_GETFL) != O_RDWR ||
        fcntl(receiver, F_GETFL) != (O_RDWR | O_NONBLOCK)) return 2;
    char bytes[8];
    if (recvfrom(pair[0], bytes, sizeof(bytes), MSG_DONTWAIT, NULL, NULL) != -1 || errno != EAGAIN ||
        fcntl(sender, F_GETFL) != O_RDWR || read(receiver, bytes, 1) != -1 || errno != EAGAIN ||
        close(pair[0])) return 3;
    // The reused slot and the surviving alias now refer to different types.
    int counter = eventfd(0, EFD_NONBLOCK);
    if (counter != pair[0] || write(sender, "abcd", 4) != 4 ||
        recvfrom(receiver, bytes, 3, MSG_PEEK | MSG_DONTWAIT, NULL, NULL) != 3 ||
        memcmp(bytes, "abc", 3) || read(receiver, bytes, 2) != 2 || memcmp(bytes, "ab", 2) ||
        read(receiver, bytes, sizeof(bytes)) != 2 || memcmp(bytes, "cd", 2) ||
        sendto(receiver, "back", 4, MSG_NOSIGNAL, NULL, 0) != 4 ||
        recvfrom(sender, bytes, sizeof(bytes), MSG_DONTWAIT, NULL, NULL) != 4 ||
        memcmp(bytes, "back", 4)) return 4;
    puts("MWH_SOCKET_STREAM_PASS");
    if (!mixed_readiness(sender, receiver, counter) || close(counter)) return 5;
    puts("MWH_SOCKET_READY_PASS");

    // The queued payload precedes EOF. The incoming direction stays open.
    struct pollfd item = {receiver, POLLIN, 0};
    if (write(sender, "last", 4) != 4 || shutdown(sender, SHUT_WR) ||
        read(receiver, bytes, sizeof(bytes)) != 4 || memcmp(bytes, "last", 4) ||
        poll(&item, 1, 0) != 1 || item.revents != POLLIN || read(receiver, bytes, 1) ||
        write(receiver, "r", 1) != 1 || recvfrom(sender, bytes, 1, MSG_DONTWAIT, NULL, NULL) != 1 ||
        bytes[0] != 'r') return 6;
    struct sigaction action = {.sa_handler = pipe_handler}, previous;
    if (sigemptyset(&action.sa_mask) || sigaction(SIGPIPE, &action, &previous) ||
        sendto(sender, "n", 1, MSG_NOSIGNAL, NULL, 0) != -1 || errno != EPIPE || pipe_count ||
        write(sender, "s", 1) != -1 || errno != EPIPE || pipe_count != 1 ||
        sigaction(SIGPIPE, &previous, NULL) || close(sender) || close(receiver)) return 7;
    puts("MWH_SOCKET_SHUTDOWN_PASS");
    return 0;
}

enum scenario { normal, interrupt, restart };
struct trial {
    const char *name;
    enum scenario mode;
    int fd, tid, result;
    pid_t pid;
    char bytes[4];
    atomic_uint ready, handled, done;
};
static struct trial trials[] = {
    {.name = "READ", .mode = normal},
    {.name = "EINTR", .mode = interrupt},
    {.name = "RESTART", .mode = restart},
};
static _Thread_local struct trial *active;

static void handler(int number, siginfo_t *info, void *context) {
    (void)context;
    struct trial *trial = active;
    if (!trial) return;
    if (number != SIGUSR1 || info->si_code != SI_TKILL || info->si_pid != trial->pid)
        atomic_store_explicit(&trial->handled, 99, memory_order_release);
    else
        atomic_fetch_add_explicit(&trial->handled, 1, memory_order_release);
}

static void *worker(void *argument) {
    struct trial *trial = argument;
    active = trial;
    trial->tid = gettid();
    atomic_store_explicit(&trial->ready, 1, memory_order_release);
    // Exactly one libc read. Only a restarted syscall can park twice.
    ssize_t result = read(trial->fd, trial->bytes, sizeof(trial->bytes));
    trial->result = result < 0 ? -errno : (int)result;
    atomic_store_explicit(&trial->done, 1, memory_order_release);
    return NULL;
}

static int run_trial(struct trial *trial, const pthread_attr_t *attributes) {
    const int signaled = trial->mode != normal;
    struct sigaction previous;
    if (signaled) {
        struct sigaction action = {.sa_sigaction = handler};
        action.sa_flags = SA_SIGINFO | (trial->mode == restart ? SA_RESTART : 0);
        if (sigemptyset(&action.sa_mask) || sigaction(SIGUSR1, &action, &previous)) return 1;
    }
    int pair[2];
    if (socketpair(AF_UNIX, SOCK_STREAM, 0, pair)) return 2;
    trial->fd = pair[0];
    trial->pid = getpid();
    pthread_t thread;
    if (pthread_create(&thread, attributes, worker, trial) || !wait_for_value(&trial->ready, 1) ||
        !allow_worker_to_park() || atomic_load(&trial->done)) return 3;
    if (signaled) {
        if (pthread_kill(thread, SIGUSR1) || !wait_for_value(&trial->handled, 1)) return 4;
        if (trial->mode == restart && (!allow_worker_to_park() || atomic_load(&trial->done))) return 5;
    }
    const char *payload = trial->mode == normal ? "ping" : "pong";
    if (trial->mode != interrupt && write(pair[1], payload, 4) != 4) return 6;
    void *status = NULL;
    if (!wait_for_value(&trial->done, 1) || pthread_join(thread, &status) || status ||
        atomic_load(&trial->handled) != (unsigned)signaled ||
        trial->result != (trial->mode == interrupt ? -EINTR : 4) ||
        (trial->mode != interrupt && memcmp(trial->bytes, payload, 4))) return 7;
    if ((signaled && sigaction(SIGUSR1, &previous, NULL)) || close(pair[0]) || close(pair[1])) return 8;
    printf("MWH_SOCKET_%s_PASS %d %d\n", trial->name, trial->tid, trial->result);
    return 0;
}

int main(void) {
    int error = stream_pair();
    if (error) return error;
    pthread_attr_t attributes;
    if (pthread_attr_init(&attributes) || pthread_attr_setstacksize(&attributes, 128 * 1024)) return 8;
    for (unsigned i = 0; i < sizeof(trials) / sizeof(trials[0]); ++i) {
        error = run_trial(&trials[i], &attributes);
        if (error) {
            printf("MWH_SOCKET_FAIL %s %d\n", trials[i].name, error);
            return 20 * (int)(i + 1) + error;
        }
    }
    if (pthread_attr_destroy(&attributes)) return 9;
    puts("MWH_SOCKET_PROBE_PASS");
    return 0;
}
