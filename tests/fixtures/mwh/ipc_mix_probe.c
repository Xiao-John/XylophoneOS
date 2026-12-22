// SPDX-License-Identifier: LicenseRef-MITNC-1.0
// The locked POSIX headers omit GNU memfd_create and pipe2 declarations.
#undef _GNU_SOURCE
#define _POSIX_C_SOURCE 200809L
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <sys/epoll.h>
#include <sys/eventfd.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <unistd.h>
#include "signal_wait.h"

extern int memfd_create(const char *, unsigned int);
extern int pipe2(int pair[2], int flags);

enum { page = 4096, mfd_cloexec = 1 };
enum { file, counter, reader, count };
enum { receiving = 1, received, wait_counter, wait_data, wait_eof, done, failed };
static struct {
    int socket;
    volatile uint32_t *view;
    atomic_uint phase, reused;
} trial;

static int rights(int socket, int files[count], int sending) {
    union { struct cmsghdr align; unsigned char bytes[CMSG_SPACE(count * sizeof(int))]; } control = {0};
    char byte = sending ? 'm' : 0;
    struct iovec part = {&byte, 1};
    struct msghdr message = {.msg_iov = &part, .msg_iovlen = 1, .msg_control = control.bytes,
                             .msg_controllen = sizeof(control.bytes)};
    struct cmsghdr *header = CMSG_FIRSTHDR(&message);
    if (sending) {
        header->cmsg_level = SOL_SOCKET;
        header->cmsg_type = SCM_RIGHTS;
        header->cmsg_len = CMSG_LEN(count * sizeof(int));
        memcpy(CMSG_DATA(header), files, count * sizeof(int));
        return sendmsg(socket, &message, MSG_NOSIGNAL) == 1;
    }
    if (recvmsg(socket, &message, MSG_CMSG_CLOEXEC) != 1 || byte != 'm' ||
        message.msg_flags != MSG_CMSG_CLOEXEC || message.msg_controllen != sizeof(control.bytes)) return 0;
    header = CMSG_FIRSTHDR(&message);
    if (!header || header->cmsg_level != SOL_SOCKET || header->cmsg_type != SCM_RIGHTS ||
        header->cmsg_len != CMSG_LEN(count * sizeof(int)) || CMSG_NXTHDR(&message, header)) return 0;
    memcpy(files, CMSG_DATA(header), count * sizeof(int));
    for (int i = 0; i < count; ++i)
        if (files[i] != 10 + i || fcntl(files[i], F_GETFD) != FD_CLOEXEC) return 0;
    return 1;
}

static int watch(int ep, int op, int fd) {
    struct epoll_event event = {.events = EPOLLIN | EPOLLET | EPOLLONESHOT, .data.fd = fd};
    return !epoll_ctl(ep, op, fd, &event);
}

static int next_event(int ep, unsigned phase, int fd, uint32_t mask) {
    struct epoll_event event;
    if (phase) atomic_store_explicit(&trial.phase, phase, memory_order_release);
    int result = epoll_wait(ep, &event, 1, phase ? 5000 : 0);
    if (!mask) return result == 0;
    return result == 1 && event.data.fd == fd && event.events == mask;
}

static int consume(void) {
    int files[count];
    atomic_store_explicit(&trial.phase, receiving, memory_order_release);
    if (!rights(trial.socket, files, 0)) return 0;
    atomic_store_explicit(&trial.phase, received, memory_order_release);
    if (!wait_for_value(&trial.reused, 1)) return 0;
    volatile uint32_t *other = mmap(NULL, page, PROT_READ | PROT_WRITE, MAP_SHARED, files[file], 0);
    if (other == MAP_FAILED || other == trial.view || close(files[file]) || other[0] != 17) return 0;
    // Both mappings outlive the final file descriptor. Check each direction
    // without a syscall between the store and the load through the other VA.
    other[0] = 73;
    if (trial.view[0] != 73) return 0;
    trial.view[1023] = 91;
    if (other[1023] != 91) return 0;

    int ep = epoll_create1(EPOLL_CLOEXEC);
    int source = files[counter], pipe_in = files[reader];
    if (ep != files[file] || !watch(ep, EPOLL_CTL_ADD, source) || !watch(ep, EPOLL_CTL_ADD, pipe_in) ||
        !next_event(ep, wait_counter, source, EPOLLIN)) return 0;
    // A second write would notify ET, but ONESHOT is disabled until MOD.
    eventfd_t value;
    if (eventfd_write(source, 4) || !next_event(ep, 0, source, 0) || !watch(ep, EPOLL_CTL_MOD, source) ||
        !next_event(ep, 0, source, EPOLLIN) || eventfd_read(source, &value) || value != 21) return 0;
    char bytes[3];
    if (!next_event(ep, wait_data, pipe_in, EPOLLIN) || read(pipe_in, bytes, 3) != 3 ||
        memcmp(bytes, "mix", 3) || !watch(ep, EPOLL_CTL_MOD, pipe_in) ||
        !next_event(ep, wait_eof, pipe_in, EPOLLHUP) || read(pipe_in, bytes, 1)) return 0;
    return !close(source) && !close(pipe_in) && !close(ep) && !munmap((void *)other, page);
}

static void *worker(void *unused) {
    (void)unused;
    int ok = consume();
    atomic_store_explicit(&trial.phase, ok ? done : failed, memory_order_release);
    return ok ? NULL : &trial;
}

static int parked(unsigned phase) {
    // A release/acquire handoff precedes every wait. The guest runner also
    // checks the native park and wake trace for this exact operation.
    return wait_for_value(&trial.phase, phase) && allow_worker_to_park() &&
           atomic_load_explicit(&trial.phase, memory_order_acquire) == phase;
}

int main(void) {
    int sockets[2], pipes[2], files[count];
    if (socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, sockets)) return 1;
    trial.socket = sockets[1];
    files[file] = memfd_create("ipc", mfd_cloexec);
    files[counter] = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
    if (files[file] != 5 || files[counter] != 6 || pipe2(pipes, O_NONBLOCK | O_CLOEXEC)) return 2;
    files[reader] = pipes[0];
    int alias = dup(files[counter]);
    if (files[reader] != 7 || pipes[1] != 8 || alias != 9 || ftruncate(files[file], page)) return 3;
    trial.view = mmap(NULL, page, PROT_READ | PROT_WRITE, MAP_SHARED, files[file], 0);
    if (trial.view == MAP_FAILED) return 4;
    trial.view[0] = 17;

    pthread_attr_t attributes;
    pthread_t thread;
    if (pthread_attr_init(&attributes) || pthread_attr_setstacksize(&attributes, 128 * 1024) ||
        pthread_create(&thread, &attributes, worker, NULL) || !parked(receiving) ||
        !rights(sockets[0], files, 1) || !wait_for_value(&trial.phase, received)) return 5;
    // Wait for installation before reusing the three sender slots. The new
    // counter is independent of both the receiver and our original alias.
    for (int i = 0; i < count; ++i) if (close(files[i])) return 6;
    if (eventfd(41, EFD_NONBLOCK) != files[file] || dup(files[file]) != files[counter] ||
        dup(files[file]) != files[reader]) return 7;
    puts("MWH_IPC_MIX_RIGHTS_PASS");
    atomic_store_explicit(&trial.reused, 1, memory_order_release);
    if (!parked(wait_counter) || trial.view[0] != 73 || trial.view[1023] != 91) return 8;
    puts("MWH_IPC_MIX_SHARED_PASS");
    if (eventfd_write(alias, 17) || !parked(wait_data) || write(pipes[1], "mix", 3) != 3 ||
        !parked(wait_eof)) return 9;
    puts("MWH_IPC_MIX_EPOLL_PASS");
    void *status;
    if (close(pipes[1]) || !wait_for_value(&trial.phase, done) || pthread_join(thread, &status) ||
        status || pthread_attr_destroy(&attributes)) return 10;
    puts("MWH_IPC_MIX_EOF_PASS");
    eventfd_t untouched;
    if (eventfd_read(files[counter], &untouched) || untouched != 41 || close(sockets[0]) || close(sockets[1]))
        return 11;
    for (int i = 0; i < count; ++i) if (close(files[i])) return 12;
    if (close(alias) || trial.view[0] != 73 || munmap((void *)trial.view, page)) return 13;
    puts("MWH_IPC_MIX_PROBE_PASS");
    return 0;
}
