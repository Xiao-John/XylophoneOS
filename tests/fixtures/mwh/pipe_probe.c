// SPDX-License-Identifier: LicenseRef-MITNC-1.0
// The locked POSIX headers omit GNU pipe2 and the Linux ioctl constants.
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
#include <sys/uio.h>
#include <unistd.h>
#include "signal_wait.h"

extern int pipe2(int pair[2], int flags);
extern int ioctl(int fd, unsigned long request, ...);
extern long syscall(long number, ...);
extern pid_t gettid(void);
enum { nr_pipe = 22, get_pipe_size = 1032, bytes_available = 0x541b, atomic_bytes = 4096 };

static int available(int fd, int expected) {
    int bytes = -1;
    return !ioctl(fd, bytes_available, &bytes) && bytes == expected;
}

static int readiness(int ep, int reader, int expected) {
    struct pollfd item = {reader, POLLIN, POLLERR};
    struct epoll_event event;
    if (poll(&item, 1, 0) != !!expected || item.revents != expected ||
        epoll_wait(ep, &event, 1, 0) != !!expected) return 0;
    return !expected || (event.events == (uint32_t)expected && event.data.fd == reader);
}

static int aliases(void) {
    int pair[2];
    if (pipe2(pair, 0x40000000) != -1 || errno != EINVAL ||
        pipe2(pair, O_NONBLOCK | O_CLOEXEC)) return 1;
    int reader = dup(pair[0]), writer = dup(pair[1]);
    if (reader < 0 || writer < 0 || fcntl(pair[0], F_GETFD) != FD_CLOEXEC ||
        fcntl(pair[1], F_GETFD) != FD_CLOEXEC || fcntl(reader, F_GETFD) || fcntl(writer, F_GETFD) ||
        fcntl(reader, F_GETFL) != (O_RDONLY | O_NONBLOCK) ||
        fcntl(writer, F_GETFL) != (O_WRONLY | O_NONBLOCK) || fcntl(writer, F_SETFL, 0) ||
        fcntl(pair[1], F_GETFL) != O_WRONLY || fcntl(pair[0], F_GETFL) != (O_RDONLY | O_NONBLOCK) ||
        fcntl(pair[1], F_SETFL, O_NONBLOCK) || fcntl(writer, F_GETFL) != (O_WRONLY | O_NONBLOCK)) return 2;
    char bytes[8];
    if (read(writer, bytes, 1) != -1 || errno != EBADF || write(reader, "x", 1) != -1 || errno != EBADF ||
        lseek(reader, 0, SEEK_CUR) != -1 || errno != ESPIPE ||
        read(reader, bytes, 1) != -1 || errno != EAGAIN || close(pair[0])) return 3;
    puts("MWH_PIPE_FLAGS_PASS");

    int ep = epoll_create1(EPOLL_CLOEXEC);
    struct epoll_event watch = {.events = EPOLLIN, .data.fd = reader};
    struct iovec out[] = {{"ab", 2}, {"cde", 3}}, in[] = {{bytes, 1}, {bytes + 1, 6}};
    if (ep != pair[0] || epoll_ctl(ep, EPOLL_CTL_ADD, reader, &watch) || !readiness(ep, reader, 0) ||
        writev(pair[1], out, 2) != 5 || !available(reader, 5) || !readiness(ep, reader, POLLIN) ||
        readv(reader, in, 2) != 5 || memcmp(bytes, "abcde", 5) || !available(reader, 0) ||
        !readiness(ep, reader, 0)) return 4;
    puts("MWH_PIPE_READY_PASS");
    if (close(pair[1]) || !readiness(ep, reader, 0) || write(writer, "last", 4) != 4 ||
        close(writer) || !readiness(ep, reader, POLLIN | POLLHUP) ||
        read(reader, bytes, sizeof(bytes)) != 4 || memcmp(bytes, "last", 4) ||
        !readiness(ep, reader, POLLHUP) || read(reader, bytes, 1) || close(reader) || close(ep)) return 5;
    puts("MWH_PIPE_EOF_PASS");
    return 0;
}

static char pattern[atomic_bytes], buffer[atomic_bytes];

static int transfer(int fd, int count, int writing) {
    while (count > 0) {
        int n = count > atomic_bytes ? atomic_bytes : count;
        if (writing) {
            if (write(fd, pattern, n) != n) return 0;
        } else if (read(fd, buffer, n) != n || memcmp(pattern, buffer, n)) return 0;
        count -= n;
    }
    return 1;
}

static int atomic_write(void) {
    int pair[2];
    if (pipe2(pair, O_NONBLOCK)) return 6;
    int capacity = fcntl(pair[1], get_pipe_size);
    struct pollfd writer = {pair[1], POLLOUT, 0};
    struct iovec two[] = {{"x", 1}, {"y", 1}};
    // One free byte cannot absorb an atomic vector of two bytes.
    if (capacity < atomic_bytes || capacity % atomic_bytes || poll(&writer, 1, 0) != 1 ||
        writer.revents != POLLOUT || !transfer(pair[1], capacity - 1, 1) ||
        writev(pair[1], two, 2) != -1 || errno != EAGAIN || !available(pair[0], capacity - 1) ||
        write(pair[1], "!", 1) != 1 || !available(pair[0], capacity) || poll(&writer, 1, 0) ||
        writer.revents || write(pair[1], "x", 1) != -1 || errno != EAGAIN ||
        !transfer(pair[0], capacity - 1, 0) || read(pair[0], buffer, 1) != 1 || buffer[0] != '!' ||
        !available(pair[0], 0) || close(pair[0]) || close(pair[1])) return 7;
    printf("MWH_PIPE_ATOMIC_PASS %d\n", capacity);
    return 0;
}

static volatile sig_atomic_t broken;
static void pipe_handler(int number) {
    if (number == SIGPIPE) ++broken;
}

static int broken_pipe(void) {
    int pair[2];
    struct sigaction action = {.sa_handler = pipe_handler}, previous;
    if (sigemptyset(&action.sa_mask) || sigaction(SIGPIPE, &action, &previous) ||
        syscall(nr_pipe, pair) || close(pair[0])) return 8;
    struct pollfd item = {pair[1], 0, 0};
    if (poll(&item, 1, 0) != 1 || item.revents != POLLERR || write(pair[1], "", 0) || broken ||
        write(pair[1], "x", 1) != -1 || errno != EPIPE || broken != 1 ||
        sigaction(SIGPIPE, &previous, NULL) || close(pair[1])) return 9;
    puts("MWH_PIPE_SIGPIPE_PASS");
    return 0;
}

enum scenario { vector_read, vector_write, interrupt, restart };
struct trial {
    enum scenario mode;
    int fd, tid, result;
    char bytes[4];
    atomic_uint ready, handled, done;
};
static _Thread_local struct trial *active;
static char trailer[atomic_bytes];

static void handler(int number) {
    if (number == SIGUSR1 && active)
        atomic_fetch_add_explicit(&active->handled, 1, memory_order_release);
}

static void *worker(void *argument) {
    struct trial *trial = argument;
    struct iovec in[] = {{trial->bytes, 1}, {trial->bytes + 1, 3}};
    struct iovec out[] = {{trailer, 1024}, {trailer + 1024, atomic_bytes - 1024}};
    active = trial;
    trial->tid = gettid();
    atomic_store_explicit(&trial->ready, 1, memory_order_release);
    ssize_t count;
    if (trial->mode == vector_write) count = writev(trial->fd, out, 2);
    else if (trial->mode == vector_read) count = readv(trial->fd, in, 2);
    else count = read(trial->fd, trial->bytes, sizeof(trial->bytes));
    trial->result = count < 0 ? -errno : (int)count;
    atomic_store_explicit(&trial->done, 1, memory_order_release);
    return NULL;
}

static int run(enum scenario mode, const char *name, const pthread_attr_t *attributes) {
    int pair[2], capacity = 0;
    if (syscall(nr_pipe, pair)) return 1;
    if (mode == vector_write) {
        capacity = fcntl(pair[1], get_pipe_size);
        if (capacity < atomic_bytes || capacity % atomic_bytes ||
            !transfer(pair[1], capacity, 1) || !available(pair[0], capacity)) return 2;
    }
    int signaled = mode == interrupt || mode == restart;
    struct sigaction previous;
    if (signaled) {
        struct sigaction action = {.sa_handler = handler, .sa_flags = mode == restart ? SA_RESTART : 0};
        if (sigemptyset(&action.sa_mask) || sigaction(SIGUSR1, &action, &previous)) return 3;
    }
    // A failed handshake exits the process with a worker potentially still in flight.
    static struct trial trial;
    trial = (struct trial){.mode = mode, .fd = pair[mode == vector_write]};
    pthread_t thread;
    if (pthread_create(&thread, attributes, worker, &trial) || !wait_for_value(&trial.ready, 1) ||
        !allow_worker_to_park() || atomic_load(&trial.done)) return 4;
    if (signaled) {
        if (pthread_kill(thread, SIGUSR1) || !wait_for_value(&trial.handled, 1)) return 5;
        if (mode == restart && (!allow_worker_to_park() || atomic_load(&trial.done))) return 6;
    }
    struct iovec out[] = {{"pi", 2}, {"ng", 2}};
    if ((mode == vector_read && writev(pair[1], out, 2) != 4) ||
        (mode == vector_write && !transfer(pair[0], atomic_bytes, 0)) ||
        (mode == restart && write(pair[1], "ping", 4) != 4)) return 7;
    void *status;
    if (!wait_for_value(&trial.done, 1) || pthread_join(thread, &status) || status ||
        atomic_load(&trial.handled) != (unsigned)signaled ||
        trial.result != (mode == interrupt ? -EINTR : mode == vector_write ? atomic_bytes : 4)) return 8;
    if (mode == vector_write) {
        if (!available(pair[0], capacity) || !transfer(pair[0], capacity - atomic_bytes, 0) ||
            read(pair[0], buffer, atomic_bytes) != atomic_bytes || memcmp(buffer, trailer, atomic_bytes)) return 9;
    } else if (mode != interrupt && memcmp(trial.bytes, "ping", 4)) return 10;
    if ((signaled && sigaction(SIGUSR1, &previous, NULL)) || close(pair[0]) || close(pair[1])) return 11;
    printf("MWH_PIPE_%s_PASS %d %d\n", name, trial.tid, trial.result);
    return 0;
}

int main(void) {
    memset(pattern, 'A', sizeof(pattern));
    memset(trailer, 'B', sizeof(trailer));
    int error = aliases();
    if (error || (error = atomic_write()) || (error = broken_pipe())) return error;
    pthread_attr_t attributes;
    if (pthread_attr_init(&attributes) || pthread_attr_setstacksize(&attributes, 128 * 1024)) return 10;
    const char *names[] = {"READ", "WRITE", "EINTR", "RESTART"};
    for (unsigned i = 0; i < sizeof(names) / sizeof(names[0]); ++i) {
        error = run((enum scenario)i, names[i], &attributes);
        if (error) return (int)(i + 1) * 20 + error;
    }
    if (pthread_attr_destroy(&attributes)) return 11;
    puts("MWH_PIPE_PROBE_PASS");
    return 0;
}
