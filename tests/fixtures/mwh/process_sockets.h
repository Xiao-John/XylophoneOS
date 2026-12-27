// SPDX-License-Identifier: LicenseRef-MITNC-1.0
// Included after process_probe.c's process and wait helpers.
#include <poll.h>
#include <time.h>

static int peer_is(int fd, pid_t creator) {
    enum { linux_so_peercred = 17 };
    struct { pid_t pid; uid_t uid; gid_t gid; } peer = {0};
    socklen_t length = sizeof(peer);
    return !getsockopt(fd, SOL_SOCKET, linux_so_peercred, &peer, &length) &&
           length == sizeof(peer) && peer.pid == creator && peer.uid == getuid() && peer.gid == getgid();
}

// The XOS runner also checks actual park and wake events for these calls.
static int let_peer_block(void) {
    const struct timespec interval = {0, 150000000};
    return nanosleep(&interval, NULL);
}

static int process_stream(void) {
    int pair[2], status;
    if (socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, pair)) return 120;
    int alias = dup(pair[1]);
    if (alias < 0) return 121;
    pid_t pid = (pid_t)syscall(nr_fork);
    if (pid < 0) return 122;
    char data[4];
    if (!pid) {
        int own[2];
        if (!peer_is(alias, getppid()) || fcntl(alias, F_GETFD) ||
            socketpair(AF_UNIX, SOCK_STREAM, 0, own) || !peer_is(own[1], getpid()) ||
            close(own[0]) || close(own[1]) || fcntl(pair[0], F_SETFD, 0) ||
            fcntl(pair[0], F_SETFL, O_NONBLOCK) || close(pair[0]) || close(pair[1])) _exit(123);
        if (let_peer_block() || write(alias, "r", 1) != 1 ||
            recv(alias, data, 4, 0) != 4 || memcmp(data, "ping", 4) || read(alias, data, 1) ||
            let_peer_block() || write(alias, "pong", 4) != 4 || let_peer_block()) _exit(124);
        // Exit releases the last reference after the parent has drained "pong".
        _exit(37);
    }
    struct pollfd item = {pair[0], POLLIN, 0};
    if (close(pair[1]) || close(alias) || poll(&item, 1, -1) != 1 || item.revents != POLLIN ||
        read(pair[0], data, 1) != 1 || data[0] != 'r' || !peer_is(pair[0], getpid()) ||
        fcntl(pair[0], F_GETFD) != FD_CLOEXEC || !(fcntl(pair[0], F_GETFL) & O_NONBLOCK) ||
        fcntl(pair[0], F_SETFL, 0) || let_peer_block() || write(pair[0], "ping", 4) != 4 ||
        shutdown(pair[0], SHUT_WR) || read(pair[0], data, 4) != 4 || memcmp(data, "pong", 4) ||
        read(pair[0], data, 1) || close(pair[0]) || collect(pid, &status, 0) != pid ||
        !exited(status, 37)) return 125;
    return !mark("MWH_PROCESS_STREAM_PASS\n");
}

static int process_seqpacket(void) {
    int pair[2], status;
    if (socketpair(AF_UNIX, SOCK_SEQPACKET, 0, pair)) return 130;
    pid_t pid = fork();
    if (pid < 0) return 131;
    char data[4];
    if (!pid) {
        if (close(pair[0]) || !peer_is(pair[1], getppid()) || let_peer_block() ||
            send(pair[1], "abcdef", 6, 0) != 6 || send(pair[1], "", 0, 0) ||
            send(pair[1], "ok", 2, 0) != 2 || shutdown(pair[1], SHUT_WR) ||
            read(pair[1], data, sizeof(data)) != 3 || memcmp(data, "ack", 3)) _exit(132);
        _exit(37);
    }
    int queue = epoll_create1(EPOLL_CLOEXEC);
    const uint64_t key = UINT64_C(0xaabbccdd11223344);
    struct epoll_event event = {.events = EPOLLIN | EPOLLET, .data.u64 = key}, ready;
    if (queue < 0 || close(pair[1]) || epoll_ctl(queue, EPOLL_CTL_ADD, pair[0], &event) ||
        epoll_wait(queue, &ready, 1, -1) != 1 || ready.data.u64 != key || !(ready.events & EPOLLIN) ||
        recv(pair[0], data, 2, MSG_PEEK | MSG_TRUNC) != 6 || memcmp(data, "ab", 2) ||
        recv(pair[0], data, 3, 0) != 3 || memcmp(data, "abc", 3) ||
        recv(pair[0], data, sizeof(data), 0) || recv(pair[0], data, sizeof(data), 0) != 2 ||
        memcmp(data, "ok", 2) || read(pair[0], data, 1) || write(pair[0], "ack", 3) != 3 ||
        collect(pid, &status, 0) != pid || !exited(status, 37) ||
        send(pair[0], "!", 1, MSG_NOSIGNAL) != -1 || errno != EPIPE ||
        close(queue) || close(pair[0])) return 133;
    return !mark("MWH_PROCESS_SEQPACKET_PASS\n");
}

union process_control { struct cmsghdr align; unsigned char bytes[CMSG_SPACE(sizeof(int))]; };

static ssize_t send_right(int socket, int fd) {
    char byte = 'R';
    union process_control control = {0};
    struct iovec part = {&byte, 1};
    struct msghdr message = {.msg_iov = &part, .msg_iovlen = 1,
                             .msg_control = control.bytes, .msg_controllen = sizeof(control.bytes)};
    struct cmsghdr *header = CMSG_FIRSTHDR(&message);
    header->cmsg_level = SOL_SOCKET;
    header->cmsg_type = SCM_RIGHTS;
    header->cmsg_len = CMSG_LEN(sizeof(fd));
    memcpy(CMSG_DATA(header), &fd, sizeof(fd));
    return sendmsg(socket, &message, MSG_NOSIGNAL);
}

static int receive_right(int socket, int flags) {
    int fd;
    char byte = 0;
    union process_control control = {0};
    struct iovec part = {&byte, 1};
    struct msghdr message = {.msg_iov = &part, .msg_iovlen = 1,
                             .msg_control = control.bytes, .msg_controllen = sizeof(control.bytes)};
    if (recvmsg(socket, &message, flags) != 1 || byte != 'R' ||
        message.msg_flags != (flags & MSG_CMSG_CLOEXEC) || message.msg_controllen != sizeof(control.bytes)) return -1;
    struct cmsghdr *header = CMSG_FIRSTHDR(&message);
    if (!header || header->cmsg_level != SOL_SOCKET || header->cmsg_type != SCM_RIGHTS ||
        header->cmsg_len != CMSG_LEN(sizeof(fd))) return -1;
    memcpy(&fd, CMSG_DATA(header), sizeof(fd));
    return fcntl(fd, F_GETFD) == ((flags & MSG_CMSG_CLOEXEC) ? FD_CLOEXEC : 0) ? fd : -1;
}

static int process_rights(void) {
    int pair[2], status;
    if (socketpair(AF_UNIX, SOCK_STREAM, 0, pair)) return 140;
    int counter = eventfd(7, EFD_CLOEXEC);
    if (counter < 0 || send_right(pair[0], counter) != 1 || close(counter)) return 141;
    // Before fork the only reference is in the queue. The child receives
    // it once and sends it back to a parent whose FD layout has diverged.
    pid_t pid = (pid_t)syscall(nr_fork);
    if (pid < 0) return 142;
    if (!pid) {
        if (close(pair[0])) _exit(143);
        int fd = receive_right(pair[1], MSG_CMSG_CLOEXEC);
        if (fd < 0 || eventfd_write(fd, 6) || let_peer_block() ||
            send_right(pair[1], fd) != 1 || close(fd)) _exit(144);
        // Neither descriptor existed in the parent at the fork.
        int stream[2];
        int file = open("/lib/x86_64-linux-gnu/libc.so.6", O_RDONLY | O_CLOEXEC);
        char byte;
        if (file < 0 || read(file, &byte, 1) != 1 || byte != 0x7f || pipe(stream) ||
            write(stream[1], "t", 1) != 1 || close(stream[1]) ||
            send_right(pair[1], stream[0]) != 1 || close(stream[0]) ||
            send_right(pair[1], file) != 1 || close(file)) _exit(147);
        _exit(37);
    }
    if (close(pair[1])) return 145;
    int guard = eventfd(91, EFD_NONBLOCK);
    int peeked = receive_right(pair[0], MSG_PEEK | MSG_CMSG_CLOEXEC);
    int received = receive_right(pair[0], 0);
    eventfd_t value;
    if (guard < 0 || peeked < 0 || received < 0 || received == peeked || guard == received || guard == peeked ||
        eventfd_read(peeked, &value) || value != 13 || fcntl(peeked, F_SETFL, O_NONBLOCK) ||
        !(fcntl(received, F_GETFL) & O_NONBLOCK) || eventfd_read(received, &value) != -1 || errno != EAGAIN ||
        eventfd_read(guard, &value) || value != 91 || close(peeked) || close(received) || close(guard)) return 146;
    int stream = receive_right(pair[0], MSG_CMSG_CLOEXEC);
    int file = receive_right(pair[0], 0);
    char data[3];
    if (stream < 0 || file < 0 || read(stream, data, 1) != 1 || data[0] != 't' || read(stream, data, 1) ||
        read(file, data, 3) != 3 || memcmp(data, "ELF", 3) || close(stream) || close(file) ||
        close(pair[0]) || collect(pid, &status, 0) != pid || !exited(status, 37)) return 148;
    return !mark("MWH_PROCESS_RIGHTS_PASS\n");
}

// The remaining modes depend on the bounded queues and binding rules of XOS.
static int process_pressure(void) {
    int pair[2], status;
    unsigned char full[2048];
    memset(full, 0x5a, sizeof(full));
    if (socketpair(AF_UNIX, SOCK_SEQPACKET, 0, pair) ||
        write(pair[0], full, sizeof(full)) != sizeof(full)) return 150;
    pid_t pid = (pid_t)syscall(nr_fork);
    if (pid < 0) return 151;
    if (!pid) {
        memset(full, 0, sizeof(full));
        if (close(pair[0]) || let_peer_block() || read(pair[1], full, sizeof(full)) != sizeof(full) ||
            full[0] != 0x5a || full[sizeof(full) - 1] != 0x5a) _exit(152);
        int fd = receive_right(pair[1], 0);
        eventfd_t value;
        if (fd < 0 || eventfd_read(fd, &value) || value != 42 || close(fd)) _exit(153);
        _exit(37);
    }
    int counter = eventfd(42, EFD_CLOEXEC);
    if (counter < 0 || close(pair[1]) || send_right(pair[0], counter) != 1 || close(counter) ||
        close(pair[0]) || collect(pid, &status, 0) != pid || !exited(status, 37)) return 154;
    return !mark("MWH_PROCESS_PRESSURE_PASS\n");
}

extern int memfd_create(const char *, unsigned int);
static int process_bound(void) {
    int pair[2], status;
    int fd = memfd_create("bound", 0);
    if (fd < 0 || ftruncate(fd, 4096) || socketpair(AF_UNIX, SOCK_STREAM, 0, pair) ||
        !refused() || send_right(pair[0], fd) != 1 || close(fd) || !refused()) return 160;
    fd = receive_right(pair[1], 0);
    if (fd < 0 || close(fd)) return 161;
    pid_t pid = (pid_t)syscall(nr_fork);
    if (pid < 0) return 162;
    char bytes[2048] = {0};
    if (!pid) {
        if (close(pair[0]) || read(pair[1], bytes, 1) != 1 || bytes[0] != 'x') _exit(163);
        _exit(37);
    }
    // Fill the other direction. A binding-local attachment must fail before
    // blocking for queue space. The same pair becomes local again on exit.
    fd = memfd_create("local", 0);
    if (fd < 0 || write(fd, "a", 1) != 1 || write(pair[1], bytes, sizeof(bytes)) != sizeof(bytes) ||
        send_right(pair[1], fd) != -1 || errno != EOPNOTSUPP || write(pair[0], "x", 1) != 1 ||
        collect(pid, &status, 0) != pid || !exited(status, 37) ||
        read(pair[0], bytes, sizeof(bytes)) != sizeof(bytes) || send_right(pair[1], fd) != 1 || close(fd)) return 164;
    fd = receive_right(pair[0], 0);
    if (fd < 0 || pread(fd, bytes, 1, 0) != 1 || bytes[0] != 'a' ||
        close(fd) || close(pair[0]) || close(pair[1])) return 165;
    return !mark("MWH_PROCESS_BOUND_PASS\n");
}
