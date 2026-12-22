// SPDX-License-Identifier: LicenseRef-MITNC-1.0
// Use the locked POSIX socket declarations. GNU extensions need asm/socket.h.
#undef _GNU_SOURCE
#define _POSIX_C_SOURCE 200809L
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <sys/eventfd.h>
#include <sys/socket.h>
#include <unistd.h>
#include "signal_wait.h"

extern pid_t gettid(void);
enum { linux_so_peercred = 17, batch = 8, rounds = 9 };
struct credentials { pid_t pid; uid_t uid; gid_t gid; };
union control {
    struct cmsghdr align;
    unsigned char bytes[CMSG_SPACE(batch * sizeof(int))];
};

static ssize_t send_rights(int fd, char *payload, size_t length, const int *files, size_t count) {
    struct iovec parts[batch];
    for (size_t i = 0; i < length; ++i) parts[i] = (struct iovec){payload + i, 1};
    union control control = {0};
    struct msghdr message = {.msg_iov = parts, .msg_iovlen = length, .msg_control = control.bytes,
                             .msg_controllen = CMSG_SPACE(count * sizeof(int))};
    struct cmsghdr *header = CMSG_FIRSTHDR(&message);
    header->cmsg_level = SOL_SOCKET;
    header->cmsg_type = SCM_RIGHTS;
    header->cmsg_len = CMSG_LEN(count * sizeof(int));
    memcpy(CMSG_DATA(header), files, count * sizeof(int));
    return sendmsg(fd, &message, MSG_NOSIGNAL | MSG_DONTWAIT);
}

static ssize_t receive_rights(int fd, const char *payload, size_t length, int *files, size_t count, int flags) {
    char first, rest[batch - 1];
    struct iovec parts[] = {{&first, 1}, {rest, length - 1}};
    union control control = {0};
    struct msghdr message = {.msg_iov = parts, .msg_iovlen = 2, .msg_control = control.bytes,
                             .msg_controllen = sizeof(control.bytes)};
    ssize_t result = recvmsg(fd, &message, flags);
    if (result != (ssize_t)length || first != *payload || memcmp(rest, payload + 1, length - 1) ||
        message.msg_flags != (flags & MSG_CMSG_CLOEXEC) ||
        message.msg_controllen != (count ? CMSG_SPACE(count * sizeof(int)) : 0)) return -1;
    struct cmsghdr *header = CMSG_FIRSTHDR(&message);
    if (!count) return !header ? result : -1;
    if (!header || header->cmsg_level != SOL_SOCKET || header->cmsg_type != SCM_RIGHTS ||
        header->cmsg_len != CMSG_LEN(count * sizeof(int)) || CMSG_NXTHDR(&message, header)) return -1;
    memcpy(files, CMSG_DATA(header), count * sizeof(int));
    for (size_t i = 0; i < count; ++i) {
        if (fcntl(files[i], F_GETFD) != ((flags & MSG_CMSG_CLOEXEC) ? FD_CLOEXEC : 0)) return -1;
        for (size_t j = 0; j < i; ++j) if (files[i] == files[j]) return -1;
    }
    return result;
}

static int empty(int fd) {
    char byte;
    struct iovec part = {&byte, 1};
    struct msghdr message = {.msg_iov = &part, .msg_iovlen = 1};
    return recvmsg(fd, &message, MSG_DONTWAIT) == -1 && errno == EAGAIN;
}

static int take(int fd, eventfd_t expected) {
    eventfd_t value;
    return !eventfd_read(fd, &value) && value == expected;
}

static int shared(int tx, int rx, const char *path) {
    int original[2];
    original[0] = open(path, O_RDONLY | O_CLOEXEC);
    original[1] = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
    int file = dup(original[0]), counter = dup(original[1]);
    unsigned char byte;
    if (file < 0 || counter < 0 || read(file, &byte, 1) != 1 || byte != 0x7f) return 3;
    int invalid[] = {original[0], -1};
    if (send_rights(tx, "x", 1, invalid, 2) != -1 || errno != EBADF || !empty(rx)) return 4;
    if (send_rights(tx, "abcdef", 6, original, 2) != 6 || close(original[0]) || close(original[1]) ||
        eventfd(41, EFD_NONBLOCK) != original[0] || eventfd(43, EFD_NONBLOCK) != original[1]) return 5;

    // A short peek returns its own descriptors but leaves the entire payload
    // and the reference batch available for another receive.
    int peek[2], received[2];
    if (receive_rights(rx, "abc", 3, peek, 2, MSG_PEEK | MSG_CMSG_CLOEXEC | MSG_DONTWAIT) != 3 ||
        read(peek[0], &byte, 1) != 1 || byte != 'E' || lseek(file, 0, SEEK_CUR) != 2) return 6;
    puts("MWH_RIGHTS_PEEK_PASS");
    if (receive_rights(rx, "abcd", 4, received, 2, MSG_DONTWAIT) != 4 ||
        received[0] == peek[0] || received[1] == peek[1] ||
        receive_rights(rx, "ef", 2, NULL, 0, MSG_DONTWAIT) != 2 || !empty(rx) ||
        read(received[0], &byte, 1) != 1 || byte != 'L' || read(file, &byte, 1) != 1 || byte != 'F' ||
        lseek(peek[0], 0, SEEK_CUR) != 4) return 7;
    struct pollfd items[] = {{counter, POLLIN, 0}, {peek[1], POLLIN, 0}, {received[1], POLLIN, 0}};
    if (poll(items, 3, 0) || eventfd_write(received[1], 17) || poll(items, 3, 0) != 3 ||
        items[0].revents != POLLIN || items[1].revents != POLLIN || items[2].revents != POLLIN ||
        !take(peek[1], 17) || poll(items, 3, 0) || !take(original[0], 41) || !take(original[1], 43))
        return 8;
    for (int i = 0; i < 2; ++i)
        if (close(original[i]) || close(peek[i]) || close(received[i])) return 9;
    if (close(file) || close(counter)) return 10;
    puts("MWH_RIGHTS_SHARED_PASS");
    return 0;
}

static int batches(int tx, int rx) {
    int files[batch], received[batch];
    int slot = eventfd(11, EFD_NONBLOCK);
    for (int i = 0; i < batch; ++i) files[i] = slot;
    if (slot < 0 || send_rights(tx, "12345678", batch, files, batch) != batch || close(slot) ||
        receive_rights(rx, "12345678", batch, received, batch, MSG_CMSG_CLOEXEC | MSG_DONTWAIT) != batch ||
        received[0] != slot || eventfd_write(received[0], 9) || !take(received[batch - 1], 20)) return 11;
    for (int i = 0; i < batch; ++i) if (close(received[i])) return 12;
    puts("MWH_RIGHTS_BATCH_PASS");

    // More than 256 references cross the queue. Drop half via plain reads
    // and half via recvmsg without a control buffer, checking FIFO boundaries.
    for (int round = 0; round < rounds; ++round) {
        if (eventfd(0, EFD_NONBLOCK) != slot) return 13;
        char payload[] = "ab:drop!";
        payload[0] = (char)('0' + round);
        for (int i = 0; i < 4; ++i) {
            payload[1] = (char)('a' + i);
            if (send_rights(tx, payload, batch, files, batch) != batch) return 14;
        }
        if (close(slot)) return 15;
        for (int i = 0; i < 4; ++i) {
            char data[batch];
            payload[1] = (char)('a' + i);
            struct iovec part = {data, sizeof(data)};
            struct msghdr message = {.msg_iov = &part, .msg_iovlen = 1};
            if (i & 1) {
                if (recvmsg(rx, &message, MSG_DONTWAIT) != batch || message.msg_flags != MSG_CTRUNC ||
                    message.msg_controllen) return 16;
            } else if (read(rx, data, sizeof(data)) != batch) return 17;
            if (memcmp(data, payload, sizeof(data))) return 18;
        }
    }
    if (!empty(rx) || dup(tx) != slot || close(slot)) return 19;
    printf("MWH_RIGHTS_DISCARD_PASS %d\n", rounds * 4);
    return 0;
}

static struct {
    int socket, tid, received;
    ssize_t result;
    atomic_uint ready, done;
} trial;

static void *worker(void *argument) {
    (void)argument;
    trial.tid = gettid();
    atomic_store_explicit(&trial.ready, 1, memory_order_release);
    trial.result = receive_rights(trial.socket, "wake", 4, &trial.received, 1, MSG_CMSG_CLOEXEC);
    atomic_store_explicit(&trial.done, 1, memory_order_release);
    return NULL;
}

int main(int argc, char **argv) {
    int pair[2];
    if (socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, pair)) return 1;
    struct credentials peer;
    socklen_t length = sizeof(peer);
    if (getsockopt(pair[1], SOL_SOCKET, linux_so_peercred, &peer, &length) ||
        length != sizeof(peer) || peer.pid != getpid() || peer.uid != getuid() || peer.gid != getgid()) return 2;
    printf("MWH_RIGHTS_PEER_PASS %d %u %u\n", peer.pid, peer.uid, peer.gid);
    int error = shared(pair[0], pair[1], argc > 1 ? argv[1] : "/bin/true");
    if (error) return error;
    error = batches(pair[0], pair[1]);
    if (error) return error;

    trial.socket = pair[1];
    pthread_attr_t attributes;
    pthread_t thread;
    int counter = eventfd(73, EFD_NONBLOCK);
    if (counter < 0 || pthread_attr_init(&attributes) || pthread_attr_setstacksize(&attributes, 128 * 1024) ||
        pthread_create(&thread, &attributes, worker, NULL) || !wait_for_value(&trial.ready, 1) ||
        !allow_worker_to_park() || atomic_load(&trial.done)) return 20;
    if (send_rights(pair[0], "wake", 4, &counter, 1) != 4 || close(counter)) return 21;
    void *status = NULL;
    if (!wait_for_value(&trial.done, 1) || pthread_join(thread, &status) || status ||
        pthread_attr_destroy(&attributes) || trial.result != 4 || !take(trial.received, 73) ||
        close(trial.received) || close(pair[0]) || close(pair[1])) return 22;
    printf("MWH_RIGHTS_WAIT_PASS %d %ld\n", trial.tid, (long)trial.result);
    puts("MWH_RIGHTS_PROBE_PASS");
    return 0;
}
