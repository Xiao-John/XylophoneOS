// SPDX-License-Identifier: LicenseRef-MITNC-1.0
// The locked POSIX headers omit GNU memfd and sealing declarations.
#undef _GNU_SOURCE
#define _POSIX_C_SOURCE 200809L
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdio.h>
#include <string.h>
#include <sys/epoll.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/uio.h>
#include <unistd.h>

extern int memfd_create(const char *, unsigned int);
enum {
    mfd_cloexec = 1, mfd_allow_sealing = 2, add_seals = 1033, get_seals = 1034,
    seal_seal = 1, seal_shrink = 2, seal_grow = 4, seal_write = 8, seal_future_write = 16,
    page = 4096, rw = PROT_READ | PROT_WRITE, rounds = 40
};

static int flags(void) {
    char name[251];
    memset(name, 'a', sizeof(name) - 1);
    name[sizeof(name) - 1] = 0;
    if (memfd_create(name, 0) != -1 || errno != EINVAL ||
        memfd_create("bad", 0x80000000u) != -1 || errno != EINVAL) return 1;
    for (int flag = 0; flag <= mfd_cloexec; ++flag) {
        int fd = memfd_create("plain", flag);
        if (fd < 0 || fcntl(fd, F_GETFD) != (flag ? FD_CLOEXEC : 0) ||
            (fcntl(fd, F_GETFL) & O_ACCMODE) != O_RDWR || fcntl(fd, get_seals) != seal_seal ||
            fcntl(fd, add_seals, seal_grow) != -1 || errno != EPERM || close(fd)) return 2;
    }
    puts("MWH_MEMFD_FLAGS_PASS");
    return 0;
}

static int file_io(int fd) {
    int alias = dup(fd);
    char data[8];
    struct iovec parts[] = {{"ab", 2}, {"cd", 2}};
    if (alias < 0 || fcntl(alias, F_GETFD) || fcntl(alias, get_seals) ||
        fcntl(fd, add_seals, 0x40000000) != -1 || errno != EINVAL ||
        writev(alias, parts, 2) != 4 || lseek(fd, 0, SEEK_CUR) != 4 ||
        pwrite(fd, "xy", 2, page) != 2 || pread(alias, data, 4, 0) != 4 ||
        memcmp(data, "abcd", 4) || lseek(alias, 0, SEEK_CUR) != 4) return 3;
    struct stat info;
    struct iovec split[] = {{data + 4, 1}, {data, 3}};
    memset(data, 0, sizeof(data));
    if (fstat(alias, &info) || !S_ISREG(info.st_mode) || info.st_nlink || info.st_size != page + 2 ||
        lseek(fd, 0, SEEK_SET) || readv(alias, split, 2) != 4 || data[4] != 'a' ||
        memcmp(data, "bcd", 3) || lseek(fd, 0, SEEK_CUR) != 4) return 25;
    if (ftruncate(fd, 2) || pread(alias, data, 1, 2) || ftruncate(alias, 2 * page) ||
        pread(fd, data, sizeof(data), 0) != sizeof(data) || memcmp(data, "ab\0\0\0\0\0\0", 8) ||
        pread(alias, data, 2, page) != 2 || data[0] || data[1] ||
        lseek(fd, 0, SEEK_CUR) != 4 || close(alias)) return 4;
    struct pollfd item = {fd, POLLIN | POLLOUT, 0};
    if (fstat(fd, &info) || info.st_size != 2 * page || poll(&item, 1, 0) != 1 ||
        item.revents != (POLLIN | POLLOUT)) return 26;
    int ep = epoll_create1(0);
    struct epoll_event event = {.events = EPOLLIN};
    if (ep < 0 || epoll_ctl(ep, EPOLL_CTL_ADD, fd, &event) != -1 || errno != EPERM ||
        epoll_wait(ep, &event, 1, 0) || close(ep)) return 27;
    puts("MWH_MEMFD_IO_PASS");
    return 0;
}

static int handoff(int fd, int *received) {
    int pair[2];
    if (socketpair(AF_UNIX, SOCK_STREAM, 0, pair)) return 5;
    union { struct cmsghdr align; unsigned char bytes[CMSG_SPACE(sizeof(int))]; } control = {0};
    char byte = 'q';
    struct iovec part = {&byte, 1};
    struct msghdr msg = {.msg_iov = &part, .msg_iovlen = 1, .msg_control = control.bytes,
                         .msg_controllen = sizeof(control.bytes)};
    struct cmsghdr *header = CMSG_FIRSTHDR(&msg);
    header->cmsg_level = SOL_SOCKET;
    header->cmsg_type = SCM_RIGHTS;
    header->cmsg_len = CMSG_LEN(sizeof(fd));
    memcpy(CMSG_DATA(header), &fd, sizeof(fd));
    // Only the queued right holds the old object while its FD names a new file.
    if (sendmsg(pair[0], &msg, 0) != 1 || close(fd) || memfd_create("reuse", 0) != fd ||
        write(fd, "z", 1) != 1) return 6;
    memset(&control, 0, sizeof(control));
    byte = 0;
    if (recvmsg(pair[1], &msg, MSG_CMSG_CLOEXEC) != 1 || byte != 'q' ||
        msg.msg_flags != MSG_CMSG_CLOEXEC || msg.msg_controllen != sizeof(control.bytes)) return 7;
    header = CMSG_FIRSTHDR(&msg);
    if (!header || header->cmsg_level != SOL_SOCKET || header->cmsg_type != SCM_RIGHTS ||
        header->cmsg_len != CMSG_LEN(sizeof(fd))) return 8;
    memcpy(received, CMSG_DATA(header), sizeof(fd));
    if (*received == fd || fcntl(*received, F_GETFD) != FD_CLOEXEC ||
        lseek(*received, 0, SEEK_CUR) != 4 || pread(*received, &byte, 1, 0) != 1 || byte != 'a' ||
        pread(fd, &byte, 1, 0) != 1 || byte != 'z' || close(fd) || close(pair[0]) || close(pair[1])) return 9;
    puts("MWH_MEMFD_RIGHTS_PASS");
    return 0;
}

static int shared(int fd) {
    volatile unsigned char *a = mmap(NULL, page, rw, MAP_SHARED, fd, page);
    volatile unsigned char *b = mmap(NULL, page, rw, MAP_SHARED, fd, page);
    if (a == MAP_FAILED || b == MAP_FAILED || a == b || a[0] || b[0]) return 10;
    // No syscall between either store and the load through its peer alias.
    a[0] = 41;
    if (b[0] != 41) return 11;
    b[page - 1] = 73;
    if (a[page - 1] != 73) return 12;
    char byte;
    if (pread(fd, &byte, 1, page) != 1 || byte != 41 || pread(fd, &byte, 1, 0) != 1 || byte != 'a' ||
        pwrite(fd, "t", 1, page + 1) != 1 || a[1] != 't' || b[1] != 't' ||
        mprotect((void *)a, page, PROT_NONE)) return 13;
    b[1] = 54;
    if (mprotect((void *)a, page, PROT_READ) || a[1] != 54 || mprotect((void *)a, page, rw)) return 14;
    a[1] = 62;
    if (b[1] != 62) return 15;
    volatile unsigned char *copy = mmap(NULL, 2 * page, rw, MAP_PRIVATE, fd, 0);
    if (copy == MAP_FAILED || copy[0] != 'a' || copy[page] != 41) return 28;
    copy[page - 1] = 7;
    copy[page] = 8;
    unsigned char edge[2];
    if (copy[page - 1] != 7 || copy[page] != 8 || b[0] != 41 ||
        pread(fd, edge, 2, page - 1) != 2 || edge[0] || edge[1] != 41 ||
        munmap((void *)copy, 2 * page)) return 29;
    puts("MWH_MEMFD_SHARED_PASS");

    const int limits = seal_grow | seal_shrink | seal_future_write;
    if (fcntl(fd, add_seals, limits) || fcntl(fd, get_seals) != limits ||
        ftruncate(fd, page) != -1 || errno != EPERM || ftruncate(fd, 3 * page) != -1 || errno != EPERM ||
        pwrite(fd, "x", 1, page) != -1 || errno != EPERM ||
        mmap(NULL, page, rw, MAP_SHARED, fd, page) != MAP_FAILED || errno != EPERM) return 16;
    volatile unsigned char *reader = mmap(NULL, page, PROT_READ, MAP_SHARED, fd, page);
    if (reader == MAP_FAILED || mprotect((void *)reader, page, rw) != -1 || errno != EACCES) return 17;
    a[0] = 93;
    if (b[0] != 93 || reader[0] != 93 || munmap((void *)b, page) ||
        mprotect((void *)a, page, PROT_READ)) return 18;
    // The last pre-seal alias still has VM_MAYWRITE even while read-only.
    if (fcntl(fd, add_seals, seal_write) != -1 || errno != EBUSY || fcntl(fd, get_seals) != limits ||
        mprotect((void *)a, page, rw)) return 19;
    a[0] = 99;
    if (reader[0] != 99 || munmap((void *)a, page) || fcntl(fd, add_seals, seal_write | seal_seal) ||
        fcntl(fd, get_seals) != (limits | seal_write | seal_seal) || close(fd) ||
        reader[0] != 99 || reader[page - 1] != 73 || munmap((void *)reader, page)) return 20;
    puts("MWH_MEMFD_SEALS_PASS");
    return 0;
}

// Avoid allocating a stdio buffer while the VMA table is full.
static int report(const char *line) {
    size_t length = strlen(line);
    return write(STDOUT_FILENO, line, length) == (ssize_t)length;
}

// XOS-only. Each non-fixed mmap leaves a guard gap, so the aliases
// consume separate VMAs even though they all share the same source page.
static int pressure(void) {
    enum { release = 3, max_areas = 4096 };
    int fd = memfd_create("pressure", mfd_cloexec);
    if (fd < 0 || ftruncate(fd, 3 * page)) return 30;
    volatile unsigned char *view = mmap(NULL, 3 * page, rw, MAP_SHARED, fd, 0);
    if (view == MAP_FAILED) return 31;
    view[0] = 17;
    view[page] = 29;
    view[2 * page] = 43;
    void *early[release];
    volatile unsigned char *last = NULL;
    int count = 0;
    for (;;) {
        void *alias = mmap(NULL, page, rw, MAP_SHARED, fd, 0);
        if (alias == MAP_FAILED) break;
        if (count >= max_areas) return 32;
        if (count < release) early[count] = alias;
        last = alias;
        if (last[0] != 17) return 33;
        ++count;
    }
    char line[64];
    if (errno != ENOMEM || count <= release ||
        snprintf(line, sizeof(line), "MWH_MEMFD_PRESSURE_FULL_PASS %d\n", count) < 0 || !report(line)) return 34;

    void *middle = (void *)(view + page);
    if (mprotect(middle, page, PROT_READ) != -1 || errno != ENOMEM || view[page] != 29) return 35;
    view[page] = 31;
    if (view[page] != 31 || munmap(middle, page) != -1 || errno != ENOMEM || view[page] != 31) return 36;
    view[page] = 37;
    if (view[0] != 17 || view[page] != 37 || view[2 * page] != 43 ||
        !report("MWH_MEMFD_PRESSURE_ROLLBACK_PASS\n")) return 37;

    for (int i = 0; i < release; ++i)
        if (munmap(early[i], page)) return 38;
    // A kernel copy into the read-only page must fail. Restore RW to
    // merge the three fragments before testing the same middle removal.
    if (mprotect(middle, page, PROT_READ) || pread(fd, middle, 1, 0) != -1 || errno != EFAULT ||
        view[page] != 37 || mprotect(middle, page, rw)) return 39;
    view[page] = 41;
    if (munmap(middle, page) || view[0] != 17 || view[2 * page] != 43) return 40;
    const unsigned char expected[] = {17, 41, 43};
    unsigned char byte;
    for (int i = 0; i < 3; ++i)
        if (pread(fd, &byte, 1, i * page) != 1 || byte != expected[i]) return 41;
    if (close(fd) || last[0] != 17 || !report("MWH_MEMFD_PRESSURE_RECOVER_PASS\n")) return 42;
    // Leave the remaining views for native process retirement.
    last[0] = 47;
    view[2 * page] = 53;
    if (view[0] != 47 || view[2 * page] != 53 || !report("MWH_MEMFD_PRESSURE_PASS\n")) return 43;
    return 0;
}

int main(int argc, char **argv) {
    if (argc == 2 && !strcmp(argv[1], "pressure")) return pressure();
    if (argc != 1) return 44;
    int result = flags();
    if (result) return result;
    int fd = memfd_create("shared", mfd_allow_sealing), received;
    if (fd < 0 || fcntl(fd, F_GETFD)) return 21;
    if ((result = file_io(fd)) || (result = handoff(fd, &received)) || (result = shared(received))) return result;
    for (int i = 0; i < rounds; ++i) {
        if (memfd_create("round", mfd_cloexec | mfd_allow_sealing) != fd ||
            fcntl(fd, F_GETFD) != FD_CLOEXEC || fcntl(fd, get_seals) || ftruncate(fd, page)) return 22;
        volatile unsigned char *view = mmap(NULL, page, rw, MAP_SHARED, fd, 0);
        if (view == MAP_FAILED || close(fd) || view[0]) return 23;
        view[0] = (unsigned char)(i + 1);
        if (view[0] != i + 1 || munmap((void *)view, page)) return 24;
    }
    printf("MWH_MEMFD_REUSE_PASS %d\n", rounds);
    puts("MWH_MEMFD_PROBE_PASS");
    return 0;
}
