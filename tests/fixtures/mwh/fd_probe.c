// SPDX-License-Identifier: LicenseRef-MITNC-1.0
// GNU fcntl.h also imports linux/falloc.h, outside the locked header set.
#undef _GNU_SOURCE
#define _DEFAULT_SOURCE 1
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/uio.h>
#include <unistd.h>

enum { linux_close = 3, linux_dup = 32, linux_gettid = 186, linux_dup3 = 292 };
static const unsigned char elf_prefix[] = {0x7f, 'E', 'L', 'F', 2, 1, 1};

static int read_prefix(int fd, size_t start, size_t length) {
    unsigned char data[sizeof(elf_prefix)];
    return read(fd, data, length) == (ssize_t)length && !memcmp(data, elf_prefix + start, length);
}

static int mark(int fd, const char *text) {
    size_t length = strlen(text);
    return write(fd, text, length) == (ssize_t)length;
}

struct handoff {
    int alias, copy, tid;
};

static void *share_descriptors(void *argument) {
    struct handoff *state = argument;
    state->tid = (int)syscall(linux_gettid);
    // Linux x86-64 takes an unsigned int descriptor even in a 64-bit register.
    const unsigned long fd = (1UL << 32) | (unsigned)state->alias;
    state->copy = (int)syscall(linux_dup, fd);
    if (state->tid <= 0 || state->tid == getpid() || state->copy < 0 || syscall(linux_close, fd) ||
        !read_prefix(state->copy, 1, 1) || fcntl(state->copy, F_SETFL, O_NONBLOCK))
        return state;
    return NULL;
}

int main(int argc, char **argv) {
    const char *path = argc == 2 ? argv[1] : "/bin/true";
    int first = openat(AT_FDCWD, path, O_RDONLY | O_CLOEXEC);
    int second = openat(AT_FDCWD, path, O_RDONLY);
    if (first < 0 || second < 0 || first == second) return 1;
    int alias = dup(first);
    unsigned char header[4];
    if (alias < 0 || !read_prefix(first, 0, 1) || !read_prefix(alias, 1, 2) ||
        !read_prefix(second, 0, 2) || pread(alias, header, sizeof(header), 0) != 4 ||
        memcmp(header, elf_prefix, sizeof(header)) || lseek(first, 0, SEEK_CUR) != 3 ||
        lseek(alias, -2, SEEK_CUR) != 1 || !read_prefix(first, 1, 3) ||
        lseek(alias, 0, SEEK_CUR) != 4 || lseek(second, 0, SEEK_CUR) != 2) return 2;
    if (!mark(STDOUT_FILENO, "MWH_FD_OFFSET_PASS\n")) return 3;

    // CLOEXEC belongs to the slot. NONBLOCK belongs to the shared description.
    if (fcntl(first, F_GETFD) != FD_CLOEXEC || fcntl(alias, F_GETFD) != 0 ||
        fcntl(alias, F_SETFD, FD_CLOEXEC) || fcntl(first, F_SETFD, 0) ||
        fcntl(alias, F_GETFD) != FD_CLOEXEC || fcntl(first, F_GETFD) != 0) return 4;
    const int flags = fcntl(first, F_GETFL);
    if (flags < 0 || (flags & (O_ACCMODE | O_NONBLOCK)) != O_RDONLY ||
        fcntl(alias, F_SETFL, flags | O_NONBLOCK) || fcntl(first, F_GETFL) != (flags | O_NONBLOCK) ||
        fcntl(second, F_GETFL) != flags || fcntl(first, F_SETFL, flags) ||
        fcntl(alias, F_GETFL) != flags) return 5;
    int low = fcntl(alias, F_DUPFD, 16);
    int high = fcntl(first, F_DUPFD_CLOEXEC, 16);
    if (low < 16 || high <= low || fcntl(low, F_GETFD) != 0 ||
        fcntl(high, F_GETFD) != FD_CLOEXEC || !mark(STDOUT_FILENO, "MWH_FD_FLAGS_PASS\n")) return 6;

    // Failed replacements must leave both the target and its cursor intact.
    if (dup2(alias, alias) != alias || dup2(-1, second) != -1 || errno != EBADF ||
        syscall(linux_dup3, alias, alias, 0) != -1 || errno != EINVAL ||
        syscall(linux_dup3, second, alias, O_NONBLOCK) != -1 || errno != EINVAL ||
        fcntl(first, F_DUPFD, -1) != -1 || errno != EINVAL ||
        lseek(alias, -1, SEEK_SET) != -1 || errno != EINVAL ||
        fcntl(alias, F_GETFD) != FD_CLOEXEC || lseek(alias, 0, SEEK_CUR) != 4 ||
        !read_prefix(second, 2, 1)) return 7;
    if (dup2(alias, second) != second || fcntl(second, F_GETFD) != 0 ||
        !read_prefix(second, 4, 1) || lseek(first, 0, SEEK_CUR) != 5 ||
        syscall(linux_dup3, alias, low, O_CLOEXEC) != low || fcntl(low, F_GETFD) != FD_CLOEXEC ||
        lseek(low, 1, SEEK_SET) != 1 || close(first) ||
        !mark(STDOUT_FILENO, "MWH_FD_REPLACE_PASS\n")) return 8;

    // The worker reuses the lowest hole and closes a descriptor in the main
    // thread's table. Joining orders all subsequent checks of the same table.
    struct handoff state = {.alias = alias};
    pthread_attr_t attributes;
    pthread_t worker;
    void *status = NULL;
    if (pthread_attr_init(&attributes) || pthread_attr_setstacksize(&attributes, 128 * 1024) ||
        pthread_create(&worker, &attributes, share_descriptors, &state) ||
        pthread_join(worker, &status) || status || pthread_attr_destroy(&attributes)) return 9;
    if (state.copy != first || fcntl(alias, F_GETFD) != -1 || errno != EBADF ||
        fcntl(state.copy, F_GETFD) != 0 || fcntl(second, F_GETFL) != (flags | O_NONBLOCK) ||
        !read_prefix(second, 2, 2) || lseek(state.copy, 0, SEEK_CUR) != 4) return 10;
    char message[64];
    int length = snprintf(message, sizeof(message), "MWH_FD_THREAD_PASS %d\n", state.tid);
    if (length <= 0 || (size_t)length >= sizeof(message) || !mark(STDOUT_FILENO, message)) return 11;

    struct stat a, b;
    if (fstat(high, &a) || fstat(state.copy, &b) || !S_ISREG(a.st_mode) ||
        a.st_ino != b.st_ino || a.st_size != b.st_size || a.st_size < 4096) return 12;
    void *mapping = mmap(NULL, 4096, PROT_READ, MAP_PRIVATE, high, 0);
    if (mapping == MAP_FAILED || lseek(high, 0, SEEK_CUR) != 4 ||
        close(high) || close(second) || close(low) || close(state.copy) ||
        close(state.copy) != -1 || errno != EBADF) return 13;

    // Recycle the last file slot for a console alias before touching the map.
    int output = dup(STDOUT_FILENO);
    if (output != first || memcmp(mapping, elf_prefix, sizeof(elf_prefix)) ||
        munmap(mapping, 4096) || !mark(output, "MWH_FD_MAP_PASS\n")) return 14;
    struct iovec parts[] = {{"MWH_FD_", 7}, {"WRITEV_PASS\n", 12}};
    if (writev(output, parts, 2) != 19 || close(output) ||
        !mark(STDOUT_FILENO, "MWH_FD_PROBE_PASS\n")) return 15;
    return 0;
}
