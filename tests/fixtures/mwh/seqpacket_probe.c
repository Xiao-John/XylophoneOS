// SPDX-License-Identifier: LicenseRef-MITNC-1.0
// The locked POSIX socket declarations do not need GNU's asm/socket.h.
#undef _GNU_SOURCE
#define _POSIX_C_SOURCE 200809L
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <sys/epoll.h>
#include <sys/eventfd.h>
#include <sys/socket.h>
#include <unistd.h>
#include "signal_wait.h"

extern pid_t gettid(void);

static int empty(int socket) {
    char byte;
    return recvfrom(socket, &byte, 1, MSG_DONTWAIT, NULL, NULL) == -1 && errno == EAGAIN;
}

static int take(int fd, eventfd_t expected) {
    eventfd_t value;
    return !eventfd_read(fd, &value) && value == expected;
}

union control {
    struct cmsghdr align;
    unsigned char bytes[CMSG_SPACE(sizeof(int))];
};

static int send_attachment(int tx, int fd) {
    union control control = {0};
    struct iovec parts[] = {{"a", 1}, {"bcdef", 5}};
    struct msghdr message = {.msg_iov = parts, .msg_iovlen = 2, .msg_control = control.bytes,
                             .msg_controllen = sizeof(control.bytes)};
    struct cmsghdr *header = CMSG_FIRSTHDR(&message);
    header->cmsg_level = SOL_SOCKET;
    header->cmsg_type = SCM_RIGHTS;
    header->cmsg_len = CMSG_LEN(sizeof(fd));
    memcpy(CMSG_DATA(header), &fd, sizeof(fd));
    return sendmsg(tx, &message, MSG_DONTWAIT | MSG_NOSIGNAL) == 6;
}

static int receive_attachment(int rx, int flags) {
    union control control = {0};
    char data[4] = {0, 0, 0, '#'};
    struct iovec parts[] = {{data, 2}, {data + 2, 1}};
    struct msghdr message = {.msg_iov = parts, .msg_iovlen = 2, .msg_control = control.bytes,
                             .msg_controllen = sizeof(control.bytes)};
    if (recvmsg(rx, &message, flags | MSG_DONTWAIT) != ((flags & MSG_TRUNC) ? 6 : 3) ||
        memcmp(data, "abc#", 4) || message.msg_flags != (MSG_TRUNC | (flags & MSG_CMSG_CLOEXEC)) ||
        message.msg_controllen != sizeof(control.bytes)) return -1;
    struct cmsghdr *header = CMSG_FIRSTHDR(&message);
    if (!header || header->cmsg_type != SCM_RIGHTS || header->cmsg_level != SOL_SOCKET ||
        header->cmsg_len != CMSG_LEN(sizeof(int))) return -1;
    int fd;
    memcpy(&fd, CMSG_DATA(header), sizeof(fd));
    return fcntl(fd, F_GETFD) == ((flags & MSG_CMSG_CLOEXEC) ? FD_CLOEXEC : 0) ? fd : -1;
}

static int records(int tx, int rx) {
    char data[8] = {0, 0, '#'};
    if (!empty(rx) || write(tx, "ab", 2) != 2 || write(tx, "cdefg", 5) != 5 ||
        recvfrom(rx, data, sizeof(data), MSG_DONTWAIT, NULL, NULL) != 2 || memcmp(data, "ab#", 3)) return 2;
    puts("MWH_SEQPACKET_RECORD_PASS");
    // Peeking reports the original length. A short read drops the tail.
    if (recvfrom(rx, data, 2, MSG_PEEK | MSG_TRUNC | MSG_DONTWAIT, NULL, NULL) != 5 ||
        memcmp(data, "cd#", 3) || read(rx, data, 3) != 3 || memcmp(data, "cde", 3) || !empty(rx)) return 3;
    puts("MWH_SEQPACKET_TRUNC_PASS");

    int original = eventfd(11, EFD_CLOEXEC | EFD_NONBLOCK);
    if (original < 0 || !send_attachment(tx, original) || close(original) ||
        eventfd(43, EFD_NONBLOCK) != original || write(tx, "next", 4) != 4) return 4;
    int peek = receive_attachment(rx, MSG_PEEK | MSG_CMSG_CLOEXEC);
    int received = receive_attachment(rx, MSG_TRUNC);
    if (peek < 0 || received < 0 || received == peek || eventfd_write(received, 5) ||
        !take(peek, 16) || !take(original, 43)) return 5;
    // The next packet must carry neither the discarded tail nor another FD.
    union control control = {0};
    struct iovec part = {data, sizeof(data)};
    struct msghdr message = {.msg_iov = &part, .msg_iovlen = 1, .msg_control = control.bytes,
                             .msg_controllen = sizeof(control.bytes)};
    if (recvmsg(rx, &message, MSG_DONTWAIT) != 4 || memcmp(data, "next", 4) ||
        message.msg_flags || message.msg_controllen || !empty(rx) ||
        close(peek) || close(received) || close(original)) return 6;
    puts("MWH_SEQPACKET_RIGHTS_PASS");
    return 0;
}

static int zero_packet(int tx, int rx) {
    int counter = eventfd(0, EFD_NONBLOCK);
    int ep = epoll_create1(EPOLL_CLOEXEC);
    struct epoll_event packet = {.events = EPOLLIN, .data.u64 = 1};
    struct epoll_event count = {.events = EPOLLIN, .data.u64 = 2};
    struct epoll_event events[2];
    struct pollfd items[] = {{rx, POLLIN, 0}, {counter, POLLIN, 0}};
    if (counter < 0 || ep < 0 || epoll_ctl(ep, EPOLL_CTL_ADD, rx, &packet) ||
        epoll_ctl(ep, EPOLL_CTL_ADD, counter, &count) || poll(items, 2, 0) || epoll_wait(ep, events, 2, 0))
        return 7;
    if (sendto(tx, "", 0, MSG_DONTWAIT | MSG_NOSIGNAL, NULL, 0) || eventfd_write(counter, 7) ||
        poll(items, 2, 0) != 2 || items[0].revents != POLLIN || items[1].revents != POLLIN ||
        epoll_wait(ep, events, 2, 0) != 2 || events[0].events != EPOLLIN || events[1].events != EPOLLIN)
        return 8;
    uint64_t a = events[0].data.u64, b = events[1].data.u64;
    char byte = '#';
    if (!((a == 1 && b == 2) || (a == 2 && b == 1)) || !take(counter, 7) ||
        recvfrom(rx, &byte, 1, MSG_PEEK | MSG_DONTWAIT, NULL, NULL) || byte != '#' ||
        poll(items, 2, 0) != 1 || items[0].revents != POLLIN || items[1].revents ||
        epoll_wait(ep, events, 2, 0) != 1 || events[0].events != EPOLLIN || events[0].data.u64 != 1 ||
        recvfrom(rx, &byte, 1, MSG_DONTWAIT, NULL, NULL) || byte != '#' || !empty(rx) ||
        poll(items, 2, 0) || items[0].revents || items[1].revents || epoll_wait(ep, events, 2, 0) ||
        close(ep) || close(counter)) return 9;
    // A zero-length read leaves either record queued. recv(0) consumes it.
    for (size_t size = 0; size <= 1; ++size) {
        if (write(tx, "z", size) != (ssize_t)size ||
            poll(items, 1, 0) != 1 || items[0].revents != POLLIN ||
            read(rx, &byte, 0) || byte != '#' ||
            poll(items, 1, 0) != 1 || items[0].revents != POLLIN ||
            recv(rx, &byte, 0, MSG_DONTWAIT) || byte != '#' ||
            poll(items, 1, 0) || items[0].revents || !empty(rx)) return 13;
    }
    puts("MWH_SEQPACKET_ZERO_PASS");
    return 0;
}

static struct {
    int rx, tid;
    ssize_t result;
    char data[8];
    atomic_uint ready, done;
} trial;

static void *reader(void *argument) {
    (void)argument;
    trial.tid = gettid();
    atomic_store_explicit(&trial.ready, 1, memory_order_release);
    trial.result = read(trial.rx, trial.data, sizeof(trial.data));
    atomic_store_explicit(&trial.done, 1, memory_order_release);
    return NULL;
}

int main(void) {
    int pair[2];
    if (socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, pair)) return 1;
    int tx = pair[0], rx = pair[1];
    int error = records(tx, rx);
    if (error) return error;
    error = zero_packet(tx, rx);
    if (error) return error;
    trial.rx = rx;
    pthread_attr_t attributes;
    pthread_t thread;
    if (pthread_attr_init(&attributes) || pthread_attr_setstacksize(&attributes, 128 * 1024) ||
        pthread_create(&thread, &attributes, reader, NULL) || !wait_for_value(&trial.ready, 1) ||
        !allow_worker_to_park() || atomic_load(&trial.done)) return 10;
    void *status = NULL;
    if (write(tx, "wake", 4) != 4 || !wait_for_value(&trial.done, 1) ||
        pthread_join(thread, &status) || status || pthread_attr_destroy(&attributes) ||
        trial.result != 4 || memcmp(trial.data, "wake", 4) || !empty(rx)) return 11;
    printf("MWH_SEQPACKET_WAIT_PASS %d %ld\n", trial.tid, (long)trial.result);

    char data[8];
    if (sendto(tx, "done", 4, MSG_NOSIGNAL, NULL, 0) != 4 || shutdown(tx, SHUT_WR) ||
        recvfrom(rx, data, sizeof(data), MSG_DONTWAIT, NULL, NULL) != 4 || memcmp(data, "done", 4) ||
        read(rx, data, 1) || recvfrom(rx, data, 1, MSG_DONTWAIT, NULL, NULL) ||
        close(tx) || close(rx)) return 12;
    puts("MWH_SEQPACKET_EOF_PASS");
    puts("MWH_SEQPACKET_PROBE_PASS");
    return 0;
}
